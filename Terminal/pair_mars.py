"""Generate a private build header without putting the pairing key in shell history."""
from getpass import getpass
from ipaddress import IPv4Address
from pathlib import Path

if __name__ == "__main__":
    address = IPv4Address(input("MARS IPv4 address: ").strip())
    key = bytes.fromhex(getpass("MARS_KEY (64 hex digits): "))
    if len(key) != 32:
        raise SystemExit("Expected a 32-byte key")
    header = Path(__file__).resolve().parent / "private" / "mars_config.h"
    header.parent.mkdir(exist_ok=True)
    header.write_text(f'#pragma once\n#define MARS_IP "{address}"\n'
                      'static const uint8_t mars_key[32] = {' +
                      ','.join(map(str, key)) + '};\n', encoding="ascii")
