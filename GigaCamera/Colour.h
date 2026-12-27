#pragma once
#include <stdint.h>

constexpr int W = 320, H = 240;
constexpr unsigned imageBytes = W * H * 2;

// GIGA DCMI receives the most significant RGB565 byte first.
inline uint16_t colourAt(const uint8_t *p, bool reverseBytes) {
  return reverseBytes ? (p[1] << 8) | p[0] : (p[0] << 8) | p[1];
}

inline void put32(uint8_t *dst, uint32_t n) {
  for (unsigned i = 0; i < 4; ++i) dst[i] = n >> (8 * i);
}

// 16-bit Windows BMP, BI_BITFIELDS with explicit RGB565 masks.
template<class Writer>
bool writeBitmap(const uint8_t *pixels, bool reverseBytes, Writer emit) {
  static_assert(W % 2 == 0, "Rows must be 4-byte aligned");
  uint8_t header[66] = {'B', 'M'};
  put32(header + 2, imageBytes + sizeof header);
  put32(header + 10, sizeof header);
  put32(header + 14, 40);
  put32(header + 18, W);
  put32(header + 22, H);
  header[26] = 1;
  header[28] = 16;
  header[30] = 3;
  put32(header + 34, imageBytes);
  put32(header + 54, 0xf800);
  put32(header + 58, 0x07e0);
  put32(header + 62, 0x001f);
  if (!emit(header, sizeof header)) return false;

  uint8_t row[W * 2];
  for (int y = H - 1; y >= 0; --y) {
    for (int x = 0; x < W; ++x) {
      uint16_t c = colourAt(pixels + 2 * (y * W + x), reverseBytes);
      row[2 * x] = c & 255;
      row[2 * x + 1] = c >> 8;
    }
    if (!emit(row, sizeof row)) return false;
  }
  return true;
}
