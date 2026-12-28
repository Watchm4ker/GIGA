"""Build, validate and install just the GIGA M7 diagnostic image."""
import argparse
import configparser
import hashlib
import os
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import urllib.request

APP = Path(__file__).resolve().parents[1]
ROOT = APP.parents[1]
SDK = ROOT / "sdk"
BUILD = APP / "build"
OUT = BUILD / "zephyr"
BOARD = "arduino_giga_r1/stm32h747xx/m7"
SHIELD = "arduino_giga_display_shield"
START, END = 0x08040000, 0x08100000
DFU_ID = "2341:0366"
BLOBS = (r"^img/whd/resources/(firmware/COMPONENT_4343W/4343WA1[.]bin|"
         r"clm/COMPONENT_4343W/COMPONENT_MURATA-1DX/4343WA1[.]clm_blob)$")
PY = sys.executable


def run(*args, cwd=ROOT):
    print("+", *args, flush=True)
    subprocess.run(args, cwd=cwd, check=True)


def west(*args, cwd=ROOT):
    run(PY, "-m", "west", *args, cwd=cwd)


def install_dfu():
    """Use the Windows x64 Arduino package, independent of the Arduino IDE."""
    if os.name != "nt":
        return
    if platform.machine().lower() not in ("amd64", "x86_64"):
        raise SystemExit("Use native x64 Windows for this setup.")
    archive = ROOT / "dfu-util-0.11-arduino6-windows_amd64.tar.gz"
    url = "https://downloads.arduino.cc/tools/dfu-util/" + archive.name
    expected = "d8f449c90520b015503b1116b4482e7cde3a22f1f329685298b29d00f506d2a0"
    urllib.request.urlretrieve(url, archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != expected:
        raise SystemExit("Arduino dfu-util download failed SHA-256 verification.")
    dest = ROOT / "dfu" / "dfu-util.exe"
    dest.parent.mkdir(exist_ok=True)
    with tarfile.open(archive) as pkg:
        dest.write_bytes(pkg.extractfile("windows_amd64/dfu-util.exe").read())
    run(dest, "--version")


def sdk_path():
    # west reuses an existing SDK of the same version even with --install-dir.
    if (SDK / "sdk_version").is_file():
        root = SDK
    else:
        listing = subprocess.check_output([PY, "-m", "west", "sdk", "list"], cwd=ROOT, text=True)
        match = re.search(r"(?m)^1[.]0[.]1:\s*path: ([^\n]+)", listing)
        if not match:
            raise SystemExit("Zephyr SDK 1.0.1 missing. Run setup first.")
        root = Path(match[1].strip())
    exe = "arm-zephyr-eabi-gcc" + (".exe" if os.name == "nt" else "")
    if ((root / "sdk_version").read_text().strip() != "1.0.1" or
            not (root / "gnu/arm-zephyr-eabi/bin" / exe).exists()):
        raise SystemExit("Expected Zephyr SDK 1.0.1 with arm-zephyr-eabi. Run setup first.")
    return root


def setup():
    if sys.prefix == sys.base_prefix:
        raise SystemExit("Run setup with the workspace virtual environment's Python.")
    if APP.parent.name != "GIGA":
        raise SystemExit("Clone as GIGA in an empty workspace, as in the README.")
    config = ROOT / ".west" / "config"
    if config.exists():
        current = configparser.ConfigParser()
        current.read(config)
        if current.get("manifest", "path", fallback="") != "GIGA":
            raise SystemExit("A different west workspace exists here. Use an empty parent folder.")
    run(PY, "-m", "pip", "install", "west==1.5.0")
    if not config.exists():
        west("init", "-l", "GIGA")
    west("update", "--narrow", "--fetch-opt=--depth=1")
    run(PY, "-m", "pip", "install", "-r", ROOT / "zephyr/scripts/requirements-base.txt",
        "zeroconf==0.154.1")
    west("blobs", "--allow-regex", BLOBS, "fetch", "hal_infineon")
    suffix = ".exe" if os.name == "nt" else ""
    compiler = SDK / "gnu/arm-zephyr-eabi/bin" / ("arm-zephyr-eabi-gcc" + suffix)
    if not compiler.exists():
        west("sdk", "install", "--version", "1.0.1", "--install-dir", SDK,
             "-t", "arm-zephyr-eabi")
    print("Using", sdk_path())
    install_dfu()
    print("Setup finished. Edit the ignored arduino_secrets.h before building for Wi-Fi.")


def check_image(out=OUT):
    from elftools.elf.elffile import ELFFile
    flags = (out / ".config").read_text(encoding="utf-8").splitlines()
    for flag in ("BOARD_ARDUINO_GIGA_R1_STM32H747XX_M7", "USE_DT_CODE_PARTITION",
                 "SHIELD_ARDUINO_GIGA_DISPLAY_SHIELD", "VIDEO_GC2145",
                 "NET_IPV6", "WIFI_AIROC", "BOARD_SERIAL_BACKEND_CDC_ACM"):
        if "CONFIG_" + flag + "=y" not in flags:
            raise SystemExit("Unexpected configuration, missing " + flag)
    binary = out / "zephyr.bin"
    data = binary.read_bytes()
    if not 8 <= len(data) <= END - START:
        raise SystemExit("Image outside the stock M7 slot.")
    sp, reset = struct.unpack_from("<II", data)
    if not (0x24000000 < sp <= 0x24080000 and sp % 8 == 0 and reset & 1
            and START <= reset - 1 < START + len(data)):
        raise SystemExit("Invalid GIGA M7 vector table.")
    with (out / "zephyr.elf").open("rb") as stream:
        elf = ELFFile(stream)
        if elf.header.e_machine != "EM_ARM" or elf.header.e_entry != reset:
            raise SystemExit("Wrong architecture or reset vector.")
        # Zephyr objcopy fills inter-section alignment holes with erased flash (FF).
        expected = bytearray([255]) * len(data)
        ranges = []
        for seg in elf.iter_segments():
            if seg["p_type"] != "PT_LOAD" or not seg["p_filesz"]:
                continue
            offset = seg["p_paddr"] - START
            end = offset + seg["p_filesz"]
            if offset < 0 or end > len(data):
                raise SystemExit("ELF and BIN disagree or extend beyond the M7 slot.")
            ranges.append((offset, end))
            for section in elf.iter_sections():
                if (section["sh_type"] == "SHT_NOBITS" or not section["sh_size"] or
                        not section["sh_flags"] & 2 or not seg.section_in_segment(section)):
                    continue
                pos = offset + section["sh_addr"] - seg["p_vaddr"]
                expected[pos:pos + section["sh_size"]] = section.data()
        if data != expected:
            raise SystemExit("BIN does not match ELF load sections.")
        if not ranges or min(ranges)[0] != 0 or max(e for _, e in ranges) != len(data):
            raise SystemExit("Unexpected image span.")
    print(f"Image OK. {len(data):,}/{END-START:,} bytes at {START:#010x}, reset {reset:#010x}")
    return binary


def build(clean=False):
    os.environ["ZEPHYR_BASE"] = str(ROOT / "zephyr")
    os.environ["ZEPHYR_SDK_INSTALL_DIR"] = str(sdk_path())
    # Recompile on creation/removal of the private header as well as content changes.
    stamp = BUILD / ".secrets-present"
    present = (APP / "arduino_secrets.h").is_file()
    mode = "always" if clean or present != stamp.exists() else "auto"
    if not present:
        print("No local arduino_secrets.h. Building for offline testing.", flush=True)
    if mode == "auto" and (BUILD / "build.ninja").is_file():
        west("build", "-d", "build", cwd=APP)
    else:
        west("build", "-p", mode, "-b", BOARD, "--shield", SHIELD, "-d", "build", ".",
             cwd=APP)
    if present:
        stamp.touch()
    else:
        stamp.unlink(missing_ok=True)
    return check_image()


def dfu_tool():
    if os.name == "nt":
        return str(ROOT / "dfu/dfu-util.exe")
    path = shutil.which("dfu-util")
    if not path:
        raise SystemExit("Install dfu-util or rerun setup on Windows.")
    return path


def one_giga(output):
    found = re.findall(r"(?im)^\s*Found DFU:\s*\[2341:0366\][^\n]*\balt=0(?:,|\s|$)", output)
    if len(found) != 1:
        raise SystemExit("Expected one Arduino GIGA DFU 2341:0366 alt 0. Double-tap RST and check WinUSB.")


def dfu(flash=False):
    if flash:
        binary = build()
    tool = dfu_tool()
    listing = subprocess.run([tool, "-l"], text=True, errors="replace",
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(listing.stdout)
    listing.check_returncode()
    one_giga(listing.stdout)
    if flash:
        run(tool, "-d", "," + DFU_ID, "-a", "0", "-s", f"{START:#010x}:leave", "-D", binary)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["setup", "build", "clean-build", "check", "dfu",
                                           "flash", "ports", "monitor"])
    parser.add_argument("port", nargs="?")
    args = parser.parse_args()
    os.environ["PATH"] = str(Path(PY).parent) + os.pathsep + os.environ["PATH"]
    if args.action == "setup":
        setup()
    elif args.action in ("build", "clean-build"):
        build(args.action == "clean-build")
    elif args.action == "check":
        check_image()
    elif args.action in ("dfu", "flash"):
        dfu(args.action == "flash")
    elif args.action == "ports":
        run(PY, "-m", "serial.tools.list_ports", "-v")
    elif args.action == "monitor":
        if not args.port:
            parser.error("Give the running board's COM port, e.g. monitor COM7")
        run(PY, "-m", "serial.tools.miniterm", args.port, "115200", "--raw")


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
