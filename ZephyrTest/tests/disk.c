/* File-backed USB stand-in for test_media.py. Only operates on temporary images. */
#include "media.h"
#include <stdio.h>
#include <stdlib.h>

static FILE *disk;
static unsigned writes, sectors;
static bool connected = true;
bool media_connected(void) { return connected; }

bool media_transfer(uint32_t lba, uint8_t *dst, const uint8_t *src, unsigned count)
{
	if (lba >= sectors || !count || count > sectors - lba || count > IO_BYTES / 512)
		abort();
	if (fseek(disk, (long)lba * 512, SEEK_SET)) return false;
	if (src) {
		writes++;
		return fwrite(src, 512, count, disk) == count;
	}
	return fread(dst, 512, count, disk) == count;
}

int main(int argc, char **argv)
{
	static uint16_t pixels[WIDTH * HEIGHT];
	if (argc != 2 || !(disk = fopen(argv[1], "r+b"))) return 2;
	if (fseek(disk, 0, SEEK_END)) return 3;
	sectors = ftell(disk) / 512;
	if (media_save(NULL) || writes) return 4;
	bool ok = media_probe(sectors);
	if (writes) return 5;
	if (!ok) return 1;
	for (int i = 0; i < WIDTH * HEIGHT; i++) pixels[i] = (uint16_t)i;
	if (!media_save(NULL) || !media_save(pixels) || !media_save(pixels) || !writes) return 6;
	connected = false;
	if (media_save(NULL)) return 7;
	return fclose(disk) ? 8 : 0;
}
