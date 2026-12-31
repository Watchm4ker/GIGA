"""Build, validate and install the GIGA M7 bench or terminal image."""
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
SDK_VERSION = "1.0.1"
SDK_NAME = f"zephyr-sdk-{SDK_VERSION}"
TOOLCHAIN = "arm-zephyr-eabi"
WINDOWS = os.name == "nt"
BUILD = APP / "build"
OUT = BUILD / "zephyr"
TERMINAL_BUILD = APP / "build-terminal"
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


def sdk_roots():
    # Older installs used sdk directly. shutil.move put the bundle one level
    # deeper if sdk already existed. Also allow a versioned sibling for recovery.
    base = ROOT / "sdk"
    return base, base / SDK_NAME, ROOT / SDK_NAME


def sdk_bundle(root):
    version = root / "sdk_version"
    return (version.is_file() and version.read_text(encoding="utf-8").strip() == SDK_VERSION
            and (root / "cmake/Zephyr-sdkConfig.cmake").is_file())


def compiler(root):
    name = TOOLCHAIN + ("-gcc.exe" if WINDOWS else "-gcc")
    return root / "gnu" / TOOLCHAIN / "bin" / name


def local_sdk():
    return next((p for p in sdk_roots() if sdk_bundle(p) and compiler(p).is_file()), None)


def sdk_path():
    root = local_sdk()
    if root:
        return root
    # west can reuse an existing SDK outside this workspace.
    listing = subprocess.run([PY, "-m", "west", "sdk", "list"], cwd=ROOT, text=True,
                             stdout=subprocess.PIPE)
    match = re.search(r"(?m)^" + re.escape(SDK_VERSION) + r":\s*path: ([^\n]+)", listing.stdout)
    if match and not listing.returncode:
        root = Path(match[1].strip())
        if sdk_bundle(root) and compiler(root).is_file():
            return root
    raise SystemExit(f"No usable {SDK_NAME} with {TOOLCHAIN}. Run board.py setup.")


def install_sdk():
    ready = local_sdk()
    if ready:
        return ready

    if WINDOWS and not shutil.which("7z"):
        # The SDK's setup.cmd requires 7z on PATH even if west found it for extraction.
        folder = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "7-Zip"
        if not (folder / "7z.exe").is_file():
            raise SystemExit("Install 7-Zip (winget install 7zip.7zip), then rerun board.py resume.")
        os.environ["PATH"] = str(folder) + os.pathsep + os.environ["PATH"]

    base, nested, alternate = sdk_roots()
    for root in (base, nested, alternate):
        script = root / ("setup.cmd" if WINDOWS else "setup.sh")
        if not (sdk_bundle(root) and script.is_file()):
            continue
        # The SDK installer skips an existing GNU target directory, even if
        # extraction stopped before gcc arrived. Do not modify that directory.
        if (root / "gnu" / TOOLCHAIN).exists():
            continue
        option = "/" if WINDOWS else "-"
        print("Finishing extracted SDK in", root, flush=True)
        run(script, option + "t", TOOLCHAIN, option + "h", option + "c", cwd=root)
        if not compiler(root).is_file():
            raise SystemExit(f"SDK setup did not produce {compiler(root)}")
        return root

    # --install-base accepts an existing parent, but the final directory must
    # be absent. Preserve partial or unrelated folders left by earlier runs.
    if not nested.exists() and not (base / "sdk_version").exists():
        parent = base
    elif not alternate.exists():
        parent = ROOT
    else:
        raise SystemExit(f"Both {nested} and {alternate} are occupied. "
                         "Check the SDK folders before retrying. Nothing was removed.")
    west("sdk", "install", "--version", SDK_VERSION, "--install-base", parent,
         "-t", TOOLCHAIN)
    return sdk_path()


def setup(resume=False):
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
    if resume:
        if not config.is_file() or not (ROOT / "zephyr/scripts/west_commands/sdk.py").is_file():
            raise SystemExit("Missing west workspace or Zephyr checkout. Run board.py setup first.")
    else:
        run(PY, "-m", "pip", "install", "west==1.5.0")
        if not config.exists():
            west("init", "-l", "GIGA")
        west("update", "--narrow", "--fetch-opt=--depth=1")
        run(PY, "-m", "pip", "install", "-r", ROOT / "zephyr/scripts/requirements-base.txt",
            "zeroconf==0.154.1")
        west("blobs", "--allow-regex", BLOBS, "fetch", "hal_infineon")
    print("Using", install_sdk())
    install_dfu()
    print("Setup finished. Edit the ignored arduino_secrets.h before building for Wi-Fi.")


def check_image(out=OUT, terminal=False):
    from elftools.elf.elffile import ELFFile
    flags = (out / ".config").read_text(encoding="utf-8").splitlines()
    host = "giga-terminal" if terminal else "giga-test"
    if f'CONFIG_NET_HOSTNAME="{host}"' not in flags:
        raise SystemExit("Incorrect firmware profile. Clean-build the requested image.")
    if terminal and not {"CONFIG_PSA_WANT_ALG_HMAC=y", "CONFIG_PSA_WANT_ALG_SHA_256=y",
                         "CONFIG_ENTROPY_STM32_RNG=y"}.issubset(flags):
        raise SystemExit("Missing terminal authentication support.")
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


def build(clean=False, terminal=False):
    directory = TERMINAL_BUILD if terminal else BUILD
    os.environ["ZEPHYR_BASE"] = str(ROOT / "zephyr")
    os.environ["ZEPHYR_SDK_INSTALL_DIR"] = str(sdk_path())
    # Recompile on creation/removal of the private header as well as content changes.
    stamp = directory / ".secrets-present"
    present = (APP / "arduino_secrets.h").is_file()
    if terminal and (not present or not (APP.parent / "Terminal/private/term_keys.h").is_file()):
        raise SystemExit("Set ZephyrTest/arduino_secrets.h and run Terminal/provision.py first.")
    mode = "always" if clean or present != stamp.exists() else "auto"
    if not present:
        print("No local arduino_secrets.h. Building for offline testing.", flush=True)
    if mode == "auto" and (directory / "build.ninja").is_file():
        west("build", "-d", directory.name, cwd=APP)
    else:
        extra = ["--", "-DGIGA_TERMINAL=ON"] if terminal else []
        west("build", "-p", mode, "-b", BOARD, "--shield", SHIELD, "-d", directory.name, ".",
             *extra, cwd=APP)
    if present:
        stamp.touch()
    else:
        stamp.unlink(missing_ok=True)
    return check_image(directory / "zephyr", terminal)


def check_wifi(reference=None):
    """Compare trusted sketch headers locally, without flashing or changing either file."""
    local = APP / "arduino_secrets.h"
    if not local.is_file():
        raise SystemExit("ZephyrTest has no arduino_secrets.h. The example is offline.")
    if reference:
        other = Path(reference).expanduser()
        label = "reference"
    else:
        candidates = (APP.parent / name / local.name for name in ("GigaCamera", "MeshProbe"))
        other = next((p for p in candidates if p.is_file()), None)
        label = other.parent.name if other else None
    if not other or not other.is_file():
        raise SystemExit("Supply the working Arduino header path after check-wifi. "
                         "Do not enter a passphrase.")
    if other.samefile(local):
        raise SystemExit("Select the working Arduino sketch's header, a separate file.")

    # Expand each header in isolation so shared include guards work. Keep all
    # values in pipes. Even a compiler diagnostic can quote an entire define.
    cc = [compiler(sdk_path()), "-x", "c", "-std=c11", "-Werror"]

    def declarations(header, prefix):
        source = (f"static const char {prefix}_ssid[] = SECRET_SSID;\n"
                  f"static const char {prefix}_pass[] = SECRET_PASS;\n").encode()
        pp = subprocess.run([*cc, "-E", "-P", "-imacros", header.resolve(), "-"],
                            input=source, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        if pp.returncode:
            raise SystemExit("Could not preprocess the Wi-Fi headers. Check their syntax locally.")
        return pp.stdout

    def valid(source):
        return subprocess.run([*cc, "-fsyntax-only", "-"], input=source,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0

    source = declarations(local, "app") + declarations(other, "ref")
    for prefix in ("app", "ref"):
        for field, low, high in (("ssid", 1, 32), ("pass", 8, 63)):
            name = f"{prefix}_{field}"
            source += (f'_Static_assert(sizeof({name}) > {low} && sizeof({name}) <= {high + 1} '
                       f'&& __builtin_strlen({name}) == sizeof({name}) - 1, "invalid");\n').encode()
    if not valid(source):
        raise SystemExit("Check both headers for valid C strings, embedded NULs and WPA2 lengths.")
    print(f"Comparing ZephyrTest with {label} using the Zephyr SDK.")
    match = True
    for field, title in (("ssid", "SSID"), ("pass", "Passphrase")):
        equal = (f"sizeof(app_{field}) == sizeof(ref_{field}) && "
                 f"__builtin_memcmp(app_{field}, ref_{field}, sizeof(app_{field})) == 0")
        same = valid(source + f'_Static_assert({equal}, "different");\n'.encode())
        if not same and not valid(source + f'_Static_assert(!({equal}), "same");\n'.encode()):
            raise SystemExit("Compiler could not compare the Wi-Fi definitions.")
        print(title, "matches" if same else "differs")
        match &= same
    if not match:
        raise SystemExit("Review the local definitions, then clean-build and flash the M7.")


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


def dfu(flash=False, terminal=False):
    if flash:
        binary = build(terminal=terminal)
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
    parser.add_argument("--terminal", action="store_true", help="Use the separate Terminal image")
    parser.add_argument("action", choices=["setup", "resume", "build", "clean-build", "check",
                                           "check-wifi", "dfu", "flash", "ports", "monitor"])
    parser.add_argument("argument", nargs="?",
                        help="Monitor port or trusted Arduino header path for check-wifi")
    args = parser.parse_args()
    if args.terminal and args.action not in ("build", "clean-build", "flash", "check"):
        parser.error("--terminal applies to build, clean-build, flash or check")
    os.environ["PATH"] = str(Path(PY).parent) + os.pathsep + os.environ["PATH"]
    if args.action in ("setup", "resume"):
        setup(resume=args.action == "resume")
    elif args.action in ("build", "clean-build"):
        build(args.action == "clean-build", args.terminal)
    elif args.action == "check":
        check_image(TERMINAL_BUILD / "zephyr" if args.terminal else OUT, args.terminal)
    elif args.action == "check-wifi":
        check_wifi(args.argument)
    elif args.action in ("dfu", "flash"):
        dfu(args.action == "flash", args.terminal)
    elif args.action == "ports":
        run(PY, "-m", "serial.tools.list_ports", "-v")
    elif args.action == "monitor":
        if not args.argument:
            parser.error("Give the running board's COM port, e.g. monitor COM7")
        run(PY, "-m", "serial.tools.miniterm", args.argument, "115200", "--raw")


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
