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
SIZE = 131072
START = 2048
TOTAL = SIZE + START + 33


def mbr(kind, start, count):
    block = bytearray(512)
    block[510:] = b"\x55\xaa"
    struct.pack_into("<B3xII", block, 450, kind, start, count)
    return block


def gpt(path, fault=None):
    entries = bytearray(128 * 128)
    struct.pack_into("<16s16sQQQ", entries, 0, EFI, b"a"*16, 40,
                     START if fault == "overlap" else 99, 0)
    struct.pack_into("<16s16sQQQ", entries, 128, BASIC, b"b"*16, START,
                     2**40 if fault == "bounds" else START+SIZE-1,
                     1 << 60 if fault == "protected" else 0)
    if fault == "multiple":
        struct.pack_into("<16s16sQQQ", entries, 256, BASIC, b"c"*16, 100, 200, 0)
    with path.open("r+b") as disk:
        disk.truncate(TOTAL * 512)
        disk.write(mbr(0xee, 1, TOTAL - 1))
        for here, other, table in [(1, TOTAL-1, 2), (TOTAL-1, 1, TOTAL-33)]:
            h = bytearray(512)
            guid = b"x" * 16 if fault == "different" and here == 1 else b"y" * 16
            struct.pack_into("<8sIIIIQQQQ16sQIII", h, 0, b"EFI PART", 65536, 92,
                             0, 0, here, other, 34, TOTAL-34, guid, table,
                             128, 128, zlib.crc32(entries))
            struct.pack_into("<I", h, 16, zlib.crc32(h[:92]))
            if (fault == "header" and here == 1) or (fault == "backup" and here != 1):
                h[60] ^= 1
            disk.seek(here * 512)
            disk.write(h)
            disk.seek(table * 512)
            disk.write(entries)
            if (fault == "table" and here == 1) or (fault == "backup table" and here != 1):
                disk.seek(table * 512 + 90)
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
            with self.subTest(fault=fault):
                gpt(path, fault)
                result = subprocess.run([self.tool, path], capture_output=True, text=True)
                self.assertEqual(result.returncode, 1)
                self.assertIn(expected, result.stdout)

    def check_disk(self, fmt, layout):
        mkfs, fsck = "mkfs." + fmt, "fsck." + fmt
        if not shutil.which(mkfs) or not shutil.which(fsck):
            self.skipTest("Install dosfstools and exfatprogs to include disk images")
        part, disk = self.root / "volume.img", self.root / "usb.img"
        with part.open("wb") as f:
            f.truncate(SIZE * 512)
        subprocess.run([mkfs, *(["-F", "32"] if fmt == "fat" else []), part],
                       check=True, capture_output=True)
        with disk.open("wb") as f:
            f.seek(START * 512)
            with part.open("rb") as p:
                shutil.copyfileobj(p, f)
            if layout == "MBR":
                f.seek(0)
                f.write(mbr(12 if fmt == "fat" else 7, START, SIZE))
        if layout == "GPT":
            gpt(disk)

        def meta():
            with disk.open("rb") as f:
                front = f.read(START * 512)
                f.seek((START + SIZE) * 512)
                return front, f.read()
        before = meta()
        result = subprocess.run([self.tool, disk], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Read-only OK " + layout, result.stdout)
        for name in ["GIGA000.TST", "GIGA000.BMP", "GIGA001.BMP"]:
            self.assertIn("Readback OK " + name, result.stdout)
        self.assertEqual(meta(), before)
        with disk.open("rb") as f:
            f.seek(START * 512)
            part.write_bytes(f.read(SIZE * 512))
        subprocess.run([fsck, "-n", part], check=True, capture_output=True)

    def test_fat32_gpt(self):
        self.check_disk("fat", "GPT")

    def test_exfat_gpt(self):
        self.check_disk("exfat", "GPT")

    def test_fat32_mbr(self):
        self.check_disk("fat", "MBR")

    def test_exfat_mbr(self):
        self.check_disk("exfat", "MBR")


if __name__ == "__main__":
    unittest.main()
