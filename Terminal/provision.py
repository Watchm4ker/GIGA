"""Prepare private GIGA keys and two board-specific deployment directories."""
import argparse
from getpass import getpass
import ipaddress
import json
from pathlib import Path
import re
import secrets
import shutil

HERE = Path(__file__).resolve().parent
DEFAULT_HOST = "giga-terminal.local"
BOARDS = (("Feather2", "code.py"), ("PicoW", "main.py"))


def read_wifi(header):
    # Never evaluate C / Python from a credentials file. Reject ambiguous escapes.
    text = header.read_text(encoding="utf-8-sig")
    result = []
    for field in ("SSID", "PASS"):
        values = re.findall(r'^[ \t]*#[ \t]*define[ \t]+SECRET_' + field +
                            r'[ \t]+("(?:[^"\\\r\n]|\\["\\])*")[ \t]*(?://.*)?$', text, re.M)
        if len(values) != 1:
            raise ValueError("Expected simple quoted SECRET_SSID and SECRET_PASS. Try --prompt.")
        result.append(json.loads(values[0]))
    return result


def destination(host):
    host = host.lower().removesuffix(".")
    if re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.local", host):
        return host
    try:
        ip = ipaddress.IPv6Address(host)
    except ValueError:
        raise ValueError("Use a .local name or the GIGA's unicast IPv6 address.") from None
    if ip.scope_id:
        raise ValueError("Omit the PC's %interface suffix on the nodes.")
    if ip.is_multicast or ip.is_loopback or ip.is_unspecified or ip.ipv4_mapped or ip.is_reserved:
        raise ValueError("Expected a unicast IPv6 address.")
    return str(ip)


def provision(host, ssid, password, private):
    host = destination(host)
    if not (1 <= len(ssid.encode()) <= 32 and 8 <= len(password.encode()) <= 63):
        raise ValueError("Expected a 1-32 byte SSID and an 8-63 byte WPA2 passphrase.")
    private.mkdir(mode=0o700, parents=True, exist_ok=True)
    source = private / "keys.json"
    if not source.exists():
        if any(private.iterdir()):
            raise ValueError("Missing keys.json in nonempty private folder. Restore it first.")
        with source.open("x", encoding="ascii") as f:
            json.dump({name: secrets.token_hex(32) for name, _ in BOARDS}, f)
    try:
        keys = json.loads(source.read_text(encoding="ascii"))
        raw = [bytes.fromhex(keys[name]) for name, _ in BOARDS]
        if len(set(raw)) != 2 or any(len(k) != 32 or not any(k) for k in raw):
            raise ValueError
    except (TypeError, ValueError, KeyError):
        raise ValueError("Invalid keys.json. Restore it from backup.") from None
    lines = ["#pragma once", "static const uint8_t node_keys[2][32] = {"]
    for slot, (name, entry) in enumerate(BOARDS):
        lines.append("    {" + ", ".join("0x%02x" % b for b in raw[slot]) + "},")
        dest = private / name
        dest.mkdir(mode=0o700, exist_ok=True)
        config = (f"SSID = {ssid!r}\nPASSWORD = {password!r}\nHOST = {host!r}\n"
                  f"NODE = {slot + 1}\nKEY = {raw[slot]!r}\n")
        (dest / "node_config.py").write_text(config, encoding="utf-8")
        for module in ("giga_link.py", "giga_net.py"):
            shutil.copyfile(HERE / "nodes" / module, dest / module)
        shutil.copyfile(HERE / "nodes" / name / entry, dest / entry)
    (private / "term_keys.h").write_text("\n".join(lines + ["};\n"]), encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", nargs="?", default=DEFAULT_HOST,
                        help="mDNS name (default giga-terminal.local) or unscoped IPv6 address")
    parser.add_argument("--prompt", action="store_true", help="Enter the nodes' Wi-Fi separately")
    args = parser.parse_args()
    header = HERE.parent / "ZephyrTest/arduino_secrets.h"
    if not header.is_file():
        parser.error("Set ZephyrTest/arduino_secrets.h for the GIGA first.")
    try:
        wifi = (input("Node SSID: "), getpass("Node Wi-Fi password: ")) if args.prompt else read_wifi(header)
        provision(args.host, *wifi, HERE / "private")
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print("Ready for", destination(args.host), "via IPv6. Keep Terminal/private local.")
    print("Copy only each board's own four files.")


if __name__ == "__main__":
    main()
