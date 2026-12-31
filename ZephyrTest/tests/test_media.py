"""Optional Linux checks using the same FatFs, partition and media code as the board."""
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest
import uuid
import zlib

APP = Path(__file__).resolve().parents[1]
FAT = APP.parents[1] / "modules/fs/fatfs"
BASIC = uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7").bytes_le
EFI = uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b").bytes_le


def geometry(sector):
    start = (1024 * 1024) // sector
    size = (64 * 1024 * 1024) // sector
    backup = 1 + (128 * 128) // sector
    return start, size, backup, start + size + backup


def mbr(kind, start, count):
    block = bytearray(512)
    block[510:] = b"\x55\xaa"
    struct.pack_into("<B3xII", block, 450, kind, start, count)
    return block


def gpt(path, fault=None, sector=512):
    start, size, backup, total = geometry(sector)
    entries = bytearray(128 * 128)
    struct.pack_into("<16s16sQQQ", entries, 0, EFI, b"a"*16, 40,
                     start if fault == "overlap" else 99, 0)
    struct.pack_into("<16s16sQQQ", entries, 128, BASIC, b"b"*16, start,
                     2**40 if fault == "bounds" else start+size-1,
                     1 << 60 if fault == "protected" else 0)
    if fault == "multiple":
        struct.pack_into("<16s16sQQQ", entries, 256, BASIC, b"c"*16, 100, 200, 0)
    with path.open("r+b") as disk:
        disk.truncate(total * sector)
        disk.write(mbr(0xee, 1, total - 1))
        for here, other, table in [(1, total-1, 2), (total-1, 1, total-backup)]:
            h = bytearray(512)
            guid = b"x" * 16 if fault == "different" and here == 1 else b"y" * 16
            struct.pack_into("<8sIIIIQQQQ16sQIII", h, 0, b"EFI PART", 65536, 92,
                             0, 0, here, other, backup+1, total-1-backup, guid, table,
                             128, 128, zlib.crc32(entries))
            struct.pack_into("<I", h, 16, zlib.crc32(h[:92]))
            if (fault == "header" and here == 1) or (fault == "backup" and here != 1):
                h[60] ^= 1
            disk.seek(here * sector)
            disk.write(h)
            disk.seek(table * sector)
            disk.write(entries)
            if (fault == "table" and here == 1) or (fault == "backup table" and here != 1):
                disk.seek(table * sector + 90)
                disk.write(b"\xff")


@unittest.skipUnless(os.name == "posix" and shutil.which("cc") and FAT.is_dir(),
                     "Requires a native C compiler and west modules")
class Media(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.root = Path(cls.temp.name)
        cls.tool = cls.root / "disk"
        subprocess.run(["cc", "-O2", "-I", APP / "src", "-I", FAT / "include",
                        "-DZEPHYR_CONFIG_OVERRIDE=giga_ff.h", APP / "tests/disk.c",
                        APP / "src/media.c", APP / "src/partition.c", FAT / "ff.c",
                        FAT / "option/ffunicode.c", "-o", cls.tool], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def test_refusals(self):
        path = self.root / "invalid.img"
        path.touch()
        for fault, expected in [("header", "header CRC"), ("backup", "header CRC"),
                                ("table", "table CRC"), ("backup table", "table CRC"),
                                ("overlap", "overlap"), ("multiple", "Multiple"),
                                ("different", "disagree"), ("protected", "Protected"),
                                ("bounds", "bounds")]:
            for sector in (512, 4096):
                with self.subTest(fault=fault, sector=sector):
                    gpt(path, fault, sector)
                    result = subprocess.run([self.tool, path, str(sector)],
                                            capture_output=True, text=True)
                    self.assertEqual(result.returncode, 1)
                    self.assertIn(expected, result.stdout)

    def check_disk(self, fmt, layout, sector=512, cluster=None):
        start, size, _, _ = geometry(sector)
        mkfs, fsck = "mkfs." + fmt, "fsck." + fmt
        if not shutil.which(mkfs) or not shutil.which(fsck):
            self.skipTest("Install dosfstools and exfatprogs to include disk images")
        part, disk = self.root / "volume.img", self.root / "usb.img"
        with part.open("wb") as f:
            f.truncate(size * sector)
        options = ["-F", "32"] if fmt == "fat" else []
        if sector != 512:
            options.extend(["-s", str(sector)])
        if cluster:
            options.extend(["-c", str(cluster)])
        subprocess.run([mkfs, *options, part], check=True, capture_output=True)
        with disk.open("wb") as f:
            f.seek(start * sector)
            with part.open("rb") as p:
                shutil.copyfileobj(p, f)
            if layout == "MBR":
                f.seek(0)
                f.write(mbr(12 if fmt == "fat" else 7, start, size))
        if layout == "GPT":
            gpt(disk, sector=sector)

        def meta():
            with disk.open("rb") as f:
                front = f.read(start * sector)
                f.seek((start + size) * sector)
                return front, f.read()
        before = meta()
        result = subprocess.run([self.tool, disk, str(sector)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        label = "exFAT" if fmt == "exfat" else "FAT32"
        self.assertIn(f"Read-only OK {layout} {label}", result.stdout)
        self.assertIn(f"sector bytes={sector} ", result.stdout)
        if cluster:
            self.assertIn(f"cluster bytes={cluster}", result.stdout)
        for name in ["GIGA000.TST", "GIGA000.BMP", "GIGA001.BMP", "GIGA000.LOG", "GIGA001.LOG"]:
            self.assertIn("Readback OK " + name, result.stdout)
        self.assertEqual(meta(), before)
        with disk.open("rb") as f:
            f.seek(start * sector)
            part.write_bytes(f.read(size * sector))
        subprocess.run([fsck, "-n", part], check=True, capture_output=True)

    def test_exfat_logical_sectors(self):
        for sector, layout in [(1024, "MBR"), (2048, "GPT"), (4096, "MBR"), (4096, "GPT")]:
            with self.subTest(sector=sector, layout=layout):
                self.check_disk("exfat", layout, sector, 128 * 1024)

    @unittest.skipUnless(shutil.which("mkfs.exfat") and shutil.which("fsck.exfat"),
                         "Requires exfatprogs")
    def test_exfat_large_unpartitioned(self):
        # Use a sparse image. Only the metadata and actual test files take space.
        disk = self.root / "large.img"
        with disk.open("wb") as f:
            f.truncate(64 * 1024**3)
        subprocess.run(["mkfs.exfat", "-c", "128K", disk], check=True, capture_output=True)
        result = subprocess.run([self.tool, disk], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Read-only OK unpartitioned exFAT start=0 sectors=134217728", result.stdout)
        self.assertIn("sector bytes=512 cluster bytes=131072", result.stdout)
        self.assertIn("Readback OK GIGA001.BMP", result.stdout)
        subprocess.run(["fsck.exfat", "-n", disk], check=True, capture_output=True)

    def test_exfat_reject_before_write(self):
        disk = self.root / "blocked.img"
        for sector, shift, flags, reason in [(512, 12, 0, "sector size differs"),
                                              (512, 9, 2, "marked dirty"),
                                              (4096, 12, 4, "media failure"),
                                              (8192, 13, 0, "Unsupported USB")]:
            with self.subTest(sector=sector, shift=shift, flags=flags):
                boot = bytearray(sector)
                boot[:11] = b"\xeb\x76\x90EXFAT   "
                boot[510:512] = b"\x55\xaa"
                struct.pack_into("<Q", boot, 72, 1)
                boot[106], boot[108] = flags, shift
                disk.write_bytes(boot)
                result = subprocess.run([self.tool, disk, str(sector)],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 1, result.stdout)
                self.assertIn(reason, result.stdout)
                self.assertEqual(disk.read_bytes(), boot)

    def test_fat32_gpt(self):
        self.check_disk("fat", "GPT")

    def test_exfat_gpt(self):
        self.check_disk("exfat", "GPT")

    def test_exfat_gpt_giga(self):
        self.check_disk("exfat", "GPT", sector=512, cluster=32768)

    def test_fat32_mbr(self):
        self.check_disk("fat", "MBR")

    def test_exfat_mbr(self):
        self.check_disk("exfat", "MBR")


if __name__ == "__main__":
    unittest.main()
