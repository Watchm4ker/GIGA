#pragma once
#include <stdbool.h>
#include <stdint.h>

struct volume {
	uint32_t start, count;
	const char *layout;
};
struct disk_source {
	uint32_t sectors, bytes;
	uint8_t *buf; /* Shared scratch space for one logical sector. */
	bool (*read)(uint32_t lba, uint8_t *data);
};
const char *select_volume(const struct disk_source *disk, struct volume *v);
uint32_t crc_update(uint32_t crc, const uint8_t *p, uint32_t size);
