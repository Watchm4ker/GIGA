#pragma once
#include <stdbool.h>
#include <stdint.h>

struct volume {
	uint32_t start, count;
	const char *layout;
};
typedef bool (*sector_read)(uint32_t lba, uint8_t *data);
const char *select_volume(uint32_t sectors, sector_read read, struct volume *v);
uint32_t crc_update(uint32_t crc, const uint8_t *p, uint32_t size);
