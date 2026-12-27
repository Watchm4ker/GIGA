"""Run the host USB adapter against temporary, sparse disk images only."""
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib
from pathlib import Path

SECTORS = 15_360_000
SIZE = 128 << 20
START = 32768
DATA = uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7")
ESP = uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b")
MSR = uuid.UUID("e3c9e316-0b5c-4db8-817d-f92df00215ae")


def image(path, kind, volume=None):
    entries = bytearray(128 * 128)
    disk_id = uuid.uuid4().bytes_le

    def entry(slot, guid, first, last, flags=0):
        struct.pack_into("<16s16sQQQ", entries, slot * 128, guid.bytes_le,
                         uuid.uuid4().bytes_le, first, last, flags)

    entry(0, ESP, 2048, 4095)
    entry(1, MSR, 4096, START if kind == "overlap" else START - 1)
    if kind != "reserved":
        end = START + SIZE // 512 - 1
        entry(6, DATA, START, end + (1 << 32) if kind == "large" else end,
              1 << 60 if kind == "protected" else 0)
        if kind == "multiple":
            entry(9, DATA, end + 1, end + 5000)

    with path.open("wb") as f:
        def put(lba, data):
            f.seek(lba * 512)
            f.write(data)

        if kind != "raw":
            mbr = bytearray(512)
            mbr[510:] = b"\x55\xaa"
            if kind == "mbr":
                mbr[450] = 7 if volume.suffix == ".exfat" else 12
                struct.pack_into("<II", mbr, 454, START, SIZE // 512)
            else:
                mbr[450] = 238
                struct.pack_into("<II", mbr, 454, 1, SECTORS - 1)
                if kind == "hybrid":
                    mbr[466] = 7
            put(0, mbr)
            f.truncate(SECTORS * 512)
        if kind not in ("raw", "mbr"):
            for here, other, table in [(1, SECTORS-1, 2), (SECTORS-1, 1, SECTORS-33)]:
                header = bytearray(512)
                struct.pack_into("<8sIIIIQQQQ16sQIII", header, 0, b"EFI PART", 65536,
                                 92, 0, 0, here, other, 34, SECTORS-34,
                                 disk_id, table, 128, 128, zlib.crc32(entries))
                struct.pack_into("<I", header, 16, zlib.crc32(header[:92]))
                if kind == "header" and here == 1:
                    header[58] ^= 1
                put(here, header)
                put(table, entries)
                if kind == "backup" and here != 1:
                    put(table + 31, b"\0" * 511 + b"\1")
        if volume:
            f.seek((0 if kind == "raw" else START) * 512)
            with volume.open("rb") as src:
                shutil.copyfileobj(src, f)


def run(exe, root):
    path = root / "disk.img"
    for kind, error in [("header", "header CRC"), ("backup", "table CRC"),
                        ("overlap", "Overlapping"), ("large", "bounds"),
                        ("protected", "Protected"), ("multiple", "Multiple"),
                        ("hybrid", "Hybrid"), ("reserved", "No GPT Basic")]:
        image(path, kind)
        subprocess.run([exe, path, str(START), error], check=True)
    for name, fmt in [("FAT32", "fat"), ("exFAT", "exfat")]:
        for kind in ("raw", "mbr", "gpt"):
            volume = root / ("volume." + fmt)
            with volume.open("wb") as f:
                f.truncate(SIZE)
            subprocess.run(["mkfs.fat", "-F", "32", volume] if fmt == "fat"
                           else ["mkfs.exfat", volume], check=True, stdout=subprocess.DEVNULL)
            image(path, kind, volume)
            start = 0 if kind == "raw" else START
            subprocess.run([exe, path, str(start), name], check=True)
            with path.open("rb") as src, volume.open("wb") as dst:
                src.seek(start * 512)
                for _ in range(SIZE >> 20):
                    dst.write(src.read(1 << 20))
            subprocess.run(["fsck." + fmt, "-n", volume], check=True)
            print(name, kind, "passed", flush=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(sys.argv[1]).resolve(), Path(tmp))
