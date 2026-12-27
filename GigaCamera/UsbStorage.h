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
  static uint64_t le64(const uint8_t *p) {
    return le32(p) | (uint64_t(le32(p + 4)) << 32);
  }

  // UEFI GPT CRC-32, updated one sector at a time.
  static uint32_t crcUpdate(uint32_t crc, const uint8_t *p, size_t n) {
    while (n--) {
      crc ^= *p++;
      for (unsigned i = 0; i < 8; ++i)
        crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    }
    return crc;
  }

  struct GptHeader {
    uint32_t start, end, table, count, checksum;
    uint8_t guid[16];
  };

  const char *readHeader(bool backup, GptHeader &h) {
    const uint32_t here = backup ? sectors - 1 : 1;
    if (!readSector(here, block)) return "GPT header read failed";
    if (memcmp(block, "EFI PART", 8) || le32(block + 8) != 0x10000)
      return "Bad GPT signature/revision";
    const uint32_t bytes = le32(block + 12);
    if (bytes < 92 || bytes > 512) return "Bad GPT header size";
    const uint32_t expected = le32(block + 16);
    memset(block + 16, 0, 4);
    if (~crcUpdate(UINT32_MAX, block, bytes) != expected) return "GPT header CRC failed";
    if (le64(block + 24) != here || le64(block + 32) != (backup ? 1 : sectors - 1))
      return "GPT header location mismatch";

    const uint64_t lo = le64(block + 40), hi = le64(block + 48);
    const uint64_t table = le64(block + 72);
    h.count = le32(block + 80);
    if (!h.count || h.count > 1024 || le32(block + 84) != 128)
      return "Unsupported GPT entry format";
    const uint32_t span = (h.count + 3) / 4;
    if (lo < 34 || lo > hi || hi >= sectors - 33 || table < 2 || table >= sectors ||
        (backup ? (table <= hi || table + span > here) : table + span > lo))
      return "Bad GPT table bounds";
    h.start = uint32_t(lo);
    h.end = uint32_t(hi);
    h.table = uint32_t(table);
    h.checksum = le32(block + 88);
    memcpy(h.guid, block + 56, 16);
    return nullptr;
  }

  const char *selectGpt() {
    // Microsoft Basic Data GUID, encoded in GPT byte order. Never choose
    // a FAT-formatted EFI System Partition or Microsoft Reserved partition.
    static const uint8_t basic[16] = {0xa2,0xa0,0xd0,0xeb,0xe5,0xb9,0x33,0x44,
                                      0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7};
    static const uint8_t empty[16] = {};
    if (sectors < 68) return "Disk too small for GPT";
    GptHeader primary, backup;
    const char *error = readHeader(false, primary);
    if (error) return error;
    error = readHeader(true, backup);
    if (error) return error;
    if (primary.start != backup.start || primary.end != backup.end ||
        primary.count != backup.count || primary.checksum != backup.checksum ||
        memcmp(primary.guid, backup.guid, 16)) return "GPT headers disagree";

    uint32_t selected = 0, beginLba = 0, endLba = 0;
    // Check all bounds before narrowing to the USB driver's 32-bit LBAs.
    // Use the backup pass to check overlap without storing the entire table.
    for (unsigned pass = 0; pass < 2; ++pass) {
      const GptHeader &h = pass ? backup : primary;
      uint32_t crc = UINT32_MAX;
      for (uint32_t i = 0; i < h.count; ++i) {
        if ((i & 3) == 0) {
          if (!readSector(h.table + i / 4, block)) return "GPT table read failed";
          crc = crcUpdate(crc, block, h.count - i < 4 ? (h.count - i) * 128 : 512);
        }
        const uint8_t *entry = block + (i & 3) * 128;
        if (!memcmp(entry, empty, 16)) continue;
        const uint64_t lo = le64(entry + 32), hi = le64(entry + 40);
        if (lo < h.start || hi > h.end || lo > hi) return "Invalid GPT partition bounds";
        if (pass) {
          if (i + 1 != selected && lo <= endLba && hi >= beginLba)
            return "Overlapping GPT partitions";
        } else if (!memcmp(entry, basic, 16)) {
          if (selected) return "Multiple GPT data partitions";
          // Skip writes to required, read-only, shadow, hidden or no-letter volumes.
          if ((entry[48] & 1) || (entry[55] & 0xf0)) return "Protected GPT data partition";
          selected = i + 1;
          beginLba = uint32_t(lo);
          endLba = uint32_t(hi);
        }
      }
      if (~crc != h.checksum) return "GPT table CRC failed";
      if (!selected) return "No GPT Basic Data partition";
    }
    Serial.print("GPT Basic Data slot "); Serial.println(selected);
    first = beginLba;
    length = endLba - beginLba + 1;
    return nullptr;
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
    unsigned protective = 0, occupied = 0;
    for (unsigned i = 0; i < 4; ++i) {
      const uint8_t *entry = block + 446 + 16 * i;
      if (entry[4]) ++occupied;
      if (entry[4] == 0xee && le32(entry + 8) == 1) ++protective;
    }
    if (protective) {
      Serial.println("GPT protective MBR");
      if (occupied != 1) return "Hybrid MBR unsupported";
      const char *error = selectGpt();
      if (error) return error;
      if (!readSector(0, block)) return "GPT volume read failed";
    } else if (!raw) {
      bool selected = false;
      for (int i = 0; i < 4; ++i) {
        const uint8_t *entry = block + 446 + 16 * i;
        const uint8_t type = entry[4];
        if (!type) continue;
        Serial.print("MBR slot "); Serial.print(i + 1);
        Serial.print(" type 0x"); Serial.println(type, HEX);
        if (type == 0xee) return "Invalid protective MBR";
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
    if (memcmp(block + 3, "EXFAT   ", 8)) {
      const uint16_t small = block[19] | (uint16_t(block[20]) << 8);
      const uint32_t total = small ? small : le32(block + 32);
      if (!total || total > length) return "FAT exceeds partition";
    }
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
