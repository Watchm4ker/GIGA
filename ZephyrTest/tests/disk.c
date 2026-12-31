/* File-backed USB stand-in for test_media.py. Only operates on temporary images. */
#include "media.h"
#include <stdio.h>
#include <stdlib.h>

static FILE *disk;
static unsigned writes, sectors, sector_bytes;
static bool connected = true;
bool media_connected(void) { return connected; }

bool media_transfer(uint32_t lba, uint8_t *dst, const uint8_t *src, unsigned count)
{
	if (lba >= sectors || !count || count > sectors - lba || count > IO_BYTES / sector_bytes)
		abort();
	if (fseek(disk, (long)lba * sector_bytes, SEEK_SET)) return false;
	if (src) {
		if (count != 1) abort();
		writes++;
		return fwrite(src, sector_bytes, count, disk) == count;
	}
	return fread(dst, sector_bytes, count, disk) == count;
}

int main(int argc, char **argv)
{
	static uint16_t pixels[WIDTH * HEIGHT];
	if ((argc != 2 && argc != 3) || !(disk = fopen(argv[1], "r+b"))) return 2;
	sector_bytes = argc == 3 ? strtoul(argv[2], NULL, 10) : 512;
	if (!sector_bytes) return 2;
	if (fseek(disk, 0, SEEK_END)) return 3;
	sectors = ftell(disk) / sector_bytes;
	if (media_save(NULL) || media_save_log("log", 3) || writes) return 4;
	bool ok = media_probe(sectors, sector_bytes);
	if (writes) return 5;
	if (!ok) return media_save(NULL) || writes ? 9 : 1;
	for (int i = 0; i < WIDTH * HEIGHT; i++) pixels[i] = (uint16_t)i;
	if (!media_save(NULL) || !media_save(pixels) || !media_save(pixels) || !writes) return 6;
	if (media_save_log("", 0) || !media_save_log("first\r\n", 7) ||
	    !media_save_log((const char *)pixels, 8192)) return 10;
	connected = false;
	if (media_save(NULL) || media_save_log("log", 3)) return 7;
	return fclose(disk) ? 8 : 0;
}
