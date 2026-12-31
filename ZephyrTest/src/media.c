/* Single-threaded FatFs adapter, shared with the disk-image tests. */
#include "media.h"
#include "partition.h"
#include <ff.h>
#include <diskio.h>
#include <string.h>
#ifdef __ZEPHYR__
#include <zephyr/sys/printk.h>
#else
#include <stdio.h>
#define printk printf
#define snprintk snprintf
#endif

static struct volume volume;
static FATFS fs;
static FIL file;
static bool verified, writing;
static uint32_t sector_size;
/* Reuse the readback buffer for partition discovery. No 4 KiB stack frames. */
static uint8_t data[IO_BYTES];
_Static_assert(FF_MIN_SS == 512 && FF_MAX_SS == IO_BYTES, "FatFs and USB sector limits");
static const char *activity = "idle";

const char *media_activity(void) { return activity; }

static void put16(uint16_t value, uint8_t *p)
{
	p[0] = value;
	p[1] = value >> 8;
}

static void put32(uint32_t value, uint8_t *p)
{
	put16(value, p);
	put16(value >> 16, p + 2);
}

static bool read_sector(uint32_t sector, uint8_t *dst)
{
	return media_transfer(sector, dst, NULL, 1);
}

DSTATUS disk_status(BYTE drive)
{
	return drive || !media_connected() || !volume.count ? STA_NOINIT : 0;
}

DSTATUS disk_initialize(BYTE drive) { return disk_status(drive); }

static DRESULT blocks(BYTE drive, BYTE *dst, const BYTE *src, LBA_t sector, UINT count)
{
	if (disk_status(drive)) return RES_NOTRDY;
	if (!count || sector >= volume.count || count > volume.count - sector) return RES_PARERR;
	while (count) {
		UINT n = count < IO_BYTES / sector_size ? count : IO_BYTES / sector_size;
		/* Keep each WRITE(10) to a single native sector during bring-up. */
		if (src) n = 1;
		if (!media_transfer(volume.start + sector, dst, src, n)) return RES_ERROR;
		if (dst) dst += sector_size * n;
		if (src) src += sector_size * n;
		sector += n;
		count -= n;
	}
	return RES_OK;
}

DRESULT disk_read(BYTE d, BYTE *p, LBA_t sector, UINT count)
{
	return blocks(d, p, NULL, sector, count);
}

DRESULT disk_write(BYTE d, const BYTE *p, LBA_t sector, UINT count)
{
	if (!writing) return RES_WRPRT;
	return blocks(d, NULL, p, sector, count);
}

DRESULT disk_ioctl(BYTE d, BYTE cmd, void *p)
{
	if (disk_status(d)) return RES_NOTRDY;
	switch (cmd) {
	case CTRL_SYNC: return RES_OK; /* Transfers block through the SCSI completion. */
	case GET_SECTOR_COUNT: *(LBA_t *)p = volume.count; return RES_OK;
	case GET_SECTOR_SIZE: *(WORD *)p = sector_size; return RES_OK;
	case GET_BLOCK_SIZE: *(DWORD *)p = 1; return RES_OK;
	default: return RES_PARERR;
	}
}

static bool mount(void)
{
	f_mount(NULL, "", 0);
	FRESULT rc = f_mount(&fs, "", 1);
	if (rc || fs.volbase || (fs.fs_type != FS_FAT32 && fs.fs_type != FS_EXFAT)) {
		printk("FatFs mount=%d type=%d volume offset=%u\n", rc, fs.fs_type, (unsigned)fs.volbase);
		return false;
	}
	return true;
}

bool media_probe(uint32_t sectors, uint32_t sector_bytes)
{
	activity = "probe";
	verified = false;
	writing = false;
	volume = (struct volume){0};
	if (!sectors || sector_bytes < FF_MIN_SS || sector_bytes > FF_MAX_SS ||
	    (sector_bytes & (sector_bytes - 1))) {
		printk("Unsupported USB capacity or sector size. Sectors=%u bytes=%u\n",
		       sectors, sector_bytes);
		return false;
	}
	sector_size = sector_bytes;
	const struct disk_source source = {sectors, sector_bytes, data, read_sector};
	const char *err = select_volume(&source, &volume);
	if (err) {
		printk("Read-only probe failed - %s\n", err);
		return false;
	}
	if (!mount()) return false;
	DIR root;
	FRESULT rc = f_opendir(&root, "/");
	if (!rc) {
		FILINFO item;
		rc = f_readdir(&root, &item);
		f_closedir(&root);
	}
	if (rc || !media_connected()) {
		printk("Root read error=%d\n", rc);
		return false;
	}
	printk("Read-only OK %s %s start=%u sectors=%u\n", volume.layout,
	       fs.fs_type == FS_EXFAT ? "exFAT" : "FAT32", volume.start, volume.count);
	printk("USB sector bytes=%u cluster bytes=%u\n", sector_size, sector_size * fs.csize);
	verified = true;
	return true;
}

static void bmp_header(uint8_t *p)
{
	/* Top-down RGB565 BITFIELDS. BMP offsets are bytes regardless of disk geometry. */
	memset(p, 0, 512);
	memcpy(p, "BM", 2);
	put32(512 + FRAME_BYTES, p + 2);
	put32(512, p + 10);
	put32(40, p + 14);
	put32(WIDTH, p + 18);
	put32((uint32_t)-HEIGHT, p + 22);
	put16(1, p + 26);
	put16(16, p + 28);
	put32(3, p + 30);
	put32(FRAME_BYTES, p + 34);
	put32(0xf800, p + 54);
	put32(0x07e0, p + 58);
	put32(0x001f, p + 62);
}

static bool write_file(const uint16_t *snapshot, const char *text, uint32_t length)
{
	bool image = snapshot != NULL;
	char name[16];
	UINT n;
	if (image) bmp_header(data);
	else if (!text) for (unsigned i = 0; i < sizeof(data); i++) data[i] = (i * 13u) ^ (i >> 8);
	const uint8_t *first = text ? (const uint8_t *)text : data;
	uint32_t head = text ? length : image ? 512 : sizeof(data);
	uint32_t size = head + (image ? FRAME_BYTES : 0);
	uint32_t crc = crc_update(UINT32_MAX, first, head);
	if (image) crc = crc_update(crc, (const uint8_t *)snapshot, FRAME_BYTES);

	activity = "create";
	writing = true;
	FRESULT rc = FR_EXIST;
	for (int i = 0; i < 1000 && rc == FR_EXIST; i++) {
		snprintk(name, sizeof(name), "GIGA%03d.%s", i, text ? "LOG" : image ? "BMP" : "TST");
		rc = f_open(&file, name, FA_WRITE | FA_CREATE_NEW);
	}
	if (rc) {
		printk("New file error=%d\n", rc);
		return false;
	}
	activity = text ? "log" : image ? "bmp-header" : "test-data";
	bool ok = !f_write(&file, first, head, &n) && n == head;
	if (image && ok) {
		activity = "pixels";
		ok = !f_write(&file, snapshot, FRAME_BYTES, &n) && n == FRAME_BYTES;
	}
	activity = "close";
	if (f_close(&file) || !ok) return false;
	writing = false;
	activity = "remount";
	if (!mount() || f_open(&file, name, FA_READ)) return false;
	activity = "readback";
	uint32_t check = UINT32_MAX;
	ok = f_size(&file) == size;
	while (size && ok) {
		unsigned want = size < sizeof(data) ? size : sizeof(data);
		ok = !f_read(&file, data, want, &n) && n == want;
		if (ok) check = crc_update(check, data, want);
		size -= want;
	}
	if (f_close(&file) || !ok || crc != check || !media_connected()) return false;
	printk("Readback OK %s CRC32 %08x\n", name, ~check);
	return true;
}

static bool save(const uint16_t *pixels, const char *text, uint32_t length)
{
	if (!verified || !media_connected()) return false;
	bool ok = write_file(pixels, text, length);
	writing = false;
	if (!ok) verified = false;
	return ok;
}

bool media_save(const uint16_t *pixels)
{
	return save(pixels, NULL, 0);
}

bool media_save_log(const char *text, uint32_t length)
{
	return text && length && length <= FRAME_BYTES && save(NULL, text, length);
}
