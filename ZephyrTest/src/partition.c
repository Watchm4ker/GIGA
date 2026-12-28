/* Adapted from GigaCamera/UsbStorage.h at 0daf345 (usb-exfat).
 * All offsets are in 512-byte sectors. Validate before narrowing to 32 bits.
 */
#include "partition.h"
#include <string.h>

static uint32_t le32(const uint8_t *b)
{
	return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static uint64_t le64(const uint8_t *b)
{
	return le32(b) | (uint64_t)le32(b + 4) << 32;
}

uint32_t crc_update(uint32_t crc, const uint8_t *p, uint32_t size)
{
	while (size--) {
		crc ^= *p++;
		for (unsigned int i = 0; i < 8; ++i) {
			crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
		}
	}
	return crc;
}

struct header {
	uint32_t lo, hi, table, entries, crc;
	uint8_t guid[16];
};

static const char *header(uint32_t sectors, sector_read read, bool backup, struct header *h)
{
	uint8_t b[512];
	uint32_t self = backup ? sectors - 1 : 1;

	if (!read(self, b)) return "GPT header I/O";
	uint32_t size = le32(b + 12), expected = le32(b + 16);
	if (memcmp(b, "EFI PART", 8) || le32(b + 8) != 0x10000 || size < 92 || size > 512)
		return "GPT header format";
	memset(b + 16, 0, 4);
	if (~crc_update(UINT32_MAX, b, size) != expected) return "GPT header CRC";
	if (le64(b + 24) != self || le64(b + 32) != (backup ? 1 : sectors - 1))
		return "GPT header location";
	uint64_t lo = le64(b + 40), hi = le64(b + 48), table = le64(b + 72);
	h->entries = le32(b + 80);
	if (h->entries < 128 || h->entries > 1024 || le32(b + 84) != 128)
		return "GPT entry format";
	uint32_t span = (h->entries + 3) / 4;
	if (lo < 34 || lo > hi || hi >= sectors - 33 || table < 2 || table >= sectors ||
	    (backup ? (table <= hi || table + span > self) : table + span > lo))
		return "GPT table bounds";
	h->lo = lo;
	h->hi = hi;
	h->table = table;
	h->crc = le32(b + 88);
	memcpy(h->guid, b + 56, 16);
	return NULL;
}

static const char *gpt(uint32_t sectors, sector_read read, struct volume *v)
{
	static const uint8_t basic[16] = {0xa2,0xa0,0xd0,0xeb,0xe5,0xb9,0x33,0x44,
					  0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7};
	static const uint8_t empty[16];
	struct header h[2];
	uint8_t b[512];
	uint32_t selected = UINT32_MAX, last = 0;

	if (sectors < 68) return "GPT too small";
	for (int n = 0; n < 2; n++) {
		const char *err = header(sectors, read, n, &h[n]);
		if (err) return err;
	}
	if (h[0].lo != h[1].lo || h[0].hi != h[1].hi || h[0].entries != h[1].entries ||
	    h[0].crc != h[1].crc || memcmp(h[0].guid, h[1].guid, 16))
		return "GPT headers disagree";

	/* Second pass checks overlap, including EFI and reserved partitions. */
	for (int n = 0; n < 2; n++) {
		uint32_t crc = UINT32_MAX;
		for (uint32_t i = 0; i < h[n].entries; i++) {
			if (!(i % 4)) {
				if (!read(h[n].table + i / 4, b)) return "GPT table I/O";
				uint32_t left = h[n].entries - i;
				crc = crc_update(crc, b, left < 4 ? left * 128 : 512);
			}
			const uint8_t *e = b + (i % 4) * 128;
			if (!memcmp(e, empty, 16)) continue;
			uint64_t lo = le64(e + 32), hi = le64(e + 40);
			if (lo > hi || lo < h[n].lo || hi > h[n].hi) return "GPT partition bounds";
			if (n) {
				if (i != selected && lo <= last && hi >= v->start)
					return "GPT overlap";
			} else if (!memcmp(e, basic, 16)) {
				if (selected != UINT32_MAX) return "Multiple GPT data partitions";
				if ((e[48] & 1) || (e[55] & 0xf0)) return "Protected GPT partition";
				selected = i;
				v->start = lo;
				last = hi;
			}
		}
		if (~crc != h[n].crc) return "GPT table CRC";
		if (selected == UINT32_MAX) return "No GPT Basic Data";
	}
	v->count = last - v->start + 1;
	v->layout = "GPT";
	return NULL;
}

static bool boot_sector(const uint8_t *b, uint32_t limit)
{
	if (b[510] != 0x55 || b[511] != 0xaa || (b[0] != 0xeb && b[0] != 0xe9)) return false;
	if (!memcmp(b + 3, "EXFAT   ", 8)) {
		return b[108] == 9 && le64(b + 72) && le64(b + 72) <= limit;
	}
	return b[11] == 0 && b[12] == 2 && b[13] && !b[17] && !b[18] && !b[22] && !b[23] &&
	       le32(b + 36) && le32(b + 32) && le32(b + 32) <= limit;
}

const char *select_volume(uint32_t sectors, sector_read read, struct volume *v)
{
	uint8_t b[512];
	*v = (struct volume){0};
	if (!sectors || !read(0, b) || b[510] != 0x55 || b[511] != 0xaa)
		return "Invalid sector zero";
	unsigned int slots = 0;
	const uint8_t *entry = NULL;
	for (int i = 0; i < 4; i++) {
		const uint8_t *p = b + 446 + 16 * i;
		if (p[4]) {
			slots++;
			entry = p;
		}
	}
	if (slots > 1) return "Multiple MBR entries";
	if (!entry) {
		*v = (struct volume){0, sectors, "unpartitioned"};
	} else if (entry[4] == 0xee) {
		if (le32(entry + 8) != 1) return "Invalid protective MBR";
		const char *err = gpt(sectors, read, v);
		if (err) return err;
	} else {
		if (entry[4] != 7 && entry[4] != 11 && entry[4] != 12) return "MBR type";
		*v = (struct volume){le32(entry + 8), le32(entry + 12), "MBR"};
		if (!v->start || !v->count || v->start >= sectors || v->count > sectors - v->start)
			return "MBR bounds";
	}
	if (!read(v->start, b) || !boot_sector(b, v->count)) return "Invalid FAT32/exFAT boot sector";
	return NULL;
}
