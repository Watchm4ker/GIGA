#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

bool auth_init(void);
bool auth_sign(unsigned slot, const uint8_t *data, size_t len, uint8_t *tag);
bool auth_verify(unsigned slot, const uint8_t *data, size_t len, const uint8_t *tag);
bool auth_nonce(uint8_t out[16]);
