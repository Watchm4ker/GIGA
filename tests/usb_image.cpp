// Host-side adapter for tests/usb_gpt.py. Only use disposable image files.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "FsLib/FsLib.h"
#include "../GigaCamera/Colour.h"
struct {
  template<class T> void print(T) {}
  template<class T> void println(T, int = 10) {}
} Serial;

struct USBHostMSD {
  FILE *f;
  uint64_t start, end;
  bool allow = false;
  bool connected() { return true; }
  bool connect() { return true; }
  int init() { return 0; }
  void deinit() {}
  int sync() { return fflush(f); }
  int get_read_size() { return 512; }
  int get_program_size() { return 512; }
  uint64_t size() { fseek(f, 0, SEEK_END); return ftell(f) - 512; }
  int read(void *p, uint64_t address, int n) {
    return fseek(f, address, SEEK_SET) || fread(p, 1, n, f) != unsigned(n);
  }
  int program(const void *p, uint64_t address, int n) {
    assert(allow && address >= start && address + n <= end);
    return fseek(f, address, SEEK_SET) || fwrite(p, 1, n, f) != unsigned(n);
  }
};
#include "../GigaCamera/UsbStorage.h"

int main(int argc, char **argv) {
  assert(argc == 4);
  uint64_t offset = std::stoull(argv[2]) * 512;
  USBHostMSD usb{fopen(argv[1], "r+b"), offset, offset + (128u << 20)};
  assert(usb.f);
  UsbStorage fs(usb);
  const char *err = fs.mount();
  if (err) {
    puts(err);
    assert(strstr(err, argv[3]));
    return 0;
  }
  assert(!strcmp(fs.name(), argv[3]));
  fs.finish();
  static uint8_t pixels[imageBytes];
  char result[44];
  for (unsigned i = 1; i <= 2; ++i) {
    unsigned next = 1;
    assert(!fs.mount());
    usb.allow = true;
    assert(strstr(fs.save(pixels, false, next, result), "Saved"));
    assert(next == i + 1);
    fs.finish();
    usb.allow = false;
  }
  assert(!fs.mount());
  FsVolume volume;
  assert(volume.begin(&fs, true, 0));
  FsFile file;
  assert(file.open(&volume, "/IMG00002.BMP", O_RDONLY));
  uint8_t magic[2];
  assert(file.size() == 153666 && file.read(magic, 2) == 2 && !memcmp(magic, "BM", 2));
  file.close();
  volume.end();
  fs.finish();
  fclose(usb.f);
}
