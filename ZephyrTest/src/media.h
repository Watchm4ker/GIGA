#pragma once
#include <stdbool.h>
#include <stdint.h>

#define WIDTH 320
#define HEIGHT 240
#define FRAME_BYTES (WIDTH * HEIGHT * 2)
#define IO_BYTES 4096

/* Backend must reject a change of drive during any operation. */
bool media_connected(void);
bool media_transfer(uint32_t lba, uint8_t *dst, const uint8_t *src, unsigned count);

bool media_probe(uint32_t sectors, uint32_t sector_bytes);
const char *media_activity(void);
bool media_save(const uint16_t *pixels);
bool media_save_log(const char *text, uint32_t size);
