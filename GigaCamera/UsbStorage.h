#pragma once

// SdFat - Adafruit Fork supplies the generic block interface. USBHostMSD
// uses byte offsets, while FsVolume addresses 512-byte logical sectors.
class UsbStorage : public FsBlockDeviceInterface {
  USBHostMSD &usb;
  FsVolume volume;
  uint32_t sectors = 0, first = 0, length = 0;
  bool writable = false;
  alignas(32) uint8_t block[512];
  static uint32_t le32(const uint8_t *p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 |
           uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
  }
  bool validRange(uint32_t sector, size_t count) {
    return usb.connected() && count && sector < length && count <= length - sector;
  }
  bool transfer(uint32_t sector, uint8_t *dst, const uint8_t *src) {
    const uint64_t addr = uint64_t(first + sector) * 512;
    int rc = dst ? usb.read(dst, addr, 512) : usb.program(src, addr, 512);
    if (rc) {
      Serial.print(dst ? "USB read failed at LBA " : "USB write failed at LBA ");
      Serial.print(first + sector);
      Serial.print(" code "); Serial.println(rc);
      return false;
    }
    return true;
  }

  // SdFat does not maintain a cached FAT32 free count. Use the same
  // unknown-count sentinel as FatFormatter, only on a verified FSInfo
  // sector inside the reserved area and only for a requested save.
  bool invalidateFreeCount() {
    if (volume.fatType() != 32) return true;
    if (!readSector(0, block)) return false;
    const uint16_t info = block[48] | (uint16_t(block[49]) << 8);
    const uint16_t reserved = block[14] | (uint16_t(block[15]) << 8);
    if (!info || info >= reserved || info >= volume.fatStartSector()) return true;
    if (!readSector(info, block)) return false;
    if (le32(block) != FSINFO_LEAD_SIGNATURE ||
        le32(block + 484) != FSINFO_STRUCT_SIGNATURE ||
        le32(block + 508) != FSINFO_TRAIL_SIGNATURE ||
        le32(block + 488) == UINT32_MAX) return true;
    memset(block + 488, 0xff, 4);
    return writeSector(info, block);
  }

 public:
  explicit UsbStorage(USBHostMSD &device) : usb(device) {}
  bool isBusy() override { return false; }
  uint32_t sectorCount() override { return length; }
  bool syncDevice() override { return usb.connected() && usb.sync() == 0; }
  bool readSector(uint32_t s, uint8_t *dst) override { return readSectors(s, dst, 1); }
  bool writeSector(uint32_t s, const uint8_t *src) override { return writeSectors(s, src, 1); }
  bool readSectors(uint32_t s, uint8_t *dst, size_t n) override {
    if (!validRange(s, n)) return false;
    for (size_t i = 0; i < n; ++i)
      if (!transfer(s + i, dst + 512 * i, nullptr)) return false;
    return true;
  }
  bool writeSectors(uint32_t s, const uint8_t *src, size_t n) override {
    if (!writable || !validRange(s, n)) return false;
    for (size_t i = 0; i < n; ++i)
      if (!transfer(s + i, nullptr, src + 512 * i)) return false;
    return true;
  }

  const char *mount() {
    writable = false;
    first = length = 0;
    if (!usb.connect()) return "No USB drive";
    int rc = usb.init();
    Serial.print("USB init code "); Serial.println(rc);
    if (rc) return "USB media not ready";
    const auto bytes = usb.get_read_size();
    Serial.print("USB sector bytes "); Serial.println((unsigned long)bytes);
    if (bytes != 512 || usb.get_program_size() != 512) return "Need 512-byte USB sectors";
    // Arduino_USBHostMbed5 0.3.1 stores READ CAPACITY's last LBA as
    // blockCount. Its size() omits the final sector.
    const uint64_t last = usb.size() / 512;
    if (!last || last >= UINT32_MAX) return "Unsupported USB capacity";
    sectors = length = uint32_t(last + 1);
    Serial.print("USB sectors "); Serial.println(sectors);
    if (!readSector(0, block)) return "USB sector 0 read failed";
    if (block[510] != 0x55 || block[511] != 0xaa) return "No boot signature";
    const bool raw = !memcmp(block + 3, "EXFAT   ", 8) ||
                     ((block[0] == 0xeb || block[0] == 0xe9) &&
                      block[11] == 0 && block[12] == 2 && block[13] != 0);
    if (!raw) {
      bool selected = false;
      for (int i = 0; i < 4; ++i) {
        const uint8_t *entry = block + 446 + 16 * i;
        const uint8_t type = entry[4];
        if (!type) continue;
        Serial.print("MBR slot "); Serial.print(i + 1);
        Serial.print(" type 0x"); Serial.println(type, HEX);
        if (type == 0xee) return "GPT layout unsupported";
        if (type != 0x04 && type != 0x06 && type != 0x07 &&
            type != 0x0b && type != 0x0c && type != 0x0e) continue;
        if (selected) return "Multiple data partitions";
        first = le32(entry + 8);
        length = le32(entry + 12);
        if (!first || first >= sectors || !length || length > sectors - first)
          return "Invalid partition bounds";
        selected = true;
      }
      if (!selected) return "No FAT data partition";
      if (!readSector(0, block)) return "Partition read failed";
    }
    Serial.print("Volume starts at LBA "); Serial.println(first);
    if (block[510] != 0x55 || block[511] != 0xaa) return "Bad volume signature";
    if (!memcmp(block + 3, "NTFS    ", 8)) return "NTFS unsupported";
    if (!memcmp(block + 3, "EXFAT   ", 8)) {
      if (block[108] != 9 || block[109] > 16) return "Unsupported exFAT geometry";
      if (le32(block + 76) || le32(block + 72) > length) return "exFAT exceeds partition";
    } else if (block[11] != 0 || block[12] != 2 || !block[13] ||
               (block[13] & (block[13] - 1))) return "Invalid FAT boot sector";
    if (!volume.begin(this, true, 0)) return "FAT/exFAT mount failed";
    Serial.print("Mounted FAT type "); Serial.println(volume.fatType());
    return nullptr;
  }

  const char *name() {
    switch (volume.fatType()) {
      case 64: return "exFAT";
      case 32: return "FAT32";
      case 16: return "FAT16";
      default: return "FAT";
    }
  }

  const char *save(const uint8_t *pixels, bool reverse, unsigned &next, char (&result)[44]) {
    FsFile file;
    char path[24];
    while (next <= 99999) {
      snprintf(path, sizeof path, "/IMG%05u.BMP", next);
      if (!volume.exists(path)) break;
      ++next;
    }
    if (next > 99999) return "No free image numbers";
    writable = true;
    if (!invalidateFreeCount()) return "FAT32 metadata I/O failed";
    if (!file.open(&volume, path, O_WRONLY | O_CREAT | O_EXCL)) return "Cannot create file";
    ++next;
    bool ok = writeBitmap(pixels, reverse, [&](const uint8_t *data, size_t n) {
      return file.write(data, n) == n;
    });
    if (!file.close() || !ok || !syncDevice()) return "Write failed - check drive";
    snprintf(result, sizeof result, "Saved %s (%s)", path, name());
    return result;
  }

  void finish() {
    writable = false;
    volume.end();
    usb.deinit();
    length = 0;
  }
};
