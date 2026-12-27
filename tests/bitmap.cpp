#include "../GigaCamera/Colour.h"
#include <cassert>
#include <cstdio>

int main() {
  static uint8_t frame[imageBytes];
  for (int reverse = 0; reverse <= 1; ++reverse) {
    for (int y = 0; y < H; ++y) {
      for (int x = 0; x < W; ++x) {
        uint16_t rgb = y < H/2 ? (x < W/2 ? 0xf800 : 0x07e0)
                               : (x < W/2 ? 0x001f : 0xffff);
        unsigned offset = 2 * (y * W + x);
        frame[offset + reverse] = rgb >> 8;
        frame[offset + 1 - reverse] = rgb & 255;
      }
    }
    FILE *out = fopen(reverse ? "reverse.bmp" : "normal.bmp", "wb");
    assert(out);
    bool ok = writeBitmap(frame, reverse, [out](const uint8_t *p, size_t n) {
      return fwrite(p, 1, n, out) == n;
    });
    assert(ok && ftell(out) == 153666);
    fclose(out);
    int calls = 0;
    bool failed = !writeBitmap(frame, reverse, [&](const uint8_t *, size_t) {
      return ++calls < 3;
    });
    assert(failed && calls == 3);
  }
}
