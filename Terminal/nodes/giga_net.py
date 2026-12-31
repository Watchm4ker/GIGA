"""IPv6 CoAP transport shared by Feather2 and PicoW. No external libraries."""
import os
import struct

MDNS = ("ff02::fb", 5353)
COAP_PORT = 5683


def packed(address):
    # These ports don't share inet_pton(). Normalise case and :: compression
    # for source checks, ignoring a receive-side zone on this one Wi-Fi NIC.
    address = address.split("%")[0]
    parts = address.split("::")
    if len(parts) == 2:
        left = parts[0].split(":") if parts[0] else []
        right = parts[1].split(":") if parts[1] else []
        words = left + ["0"] * (8 - len(left) - len(right)) + right
    else:
        words = address.split(":")
    if len(parts) > 2 or len(words) != 8 or "." in address:
        raise ValueError("Expected IPv6. Refresh node_config.py with provision.py")
    return struct.pack(">HHHHHHHH", *[int(word, 16) for word in words])


def link_local(addresses):
    for address in addresses:
        if ":" in address and packed(address)[:2] == b"\xfe\x80":
            return address.split("%")[0]
    return None


def question(host):
    # RFC 6762 sections 5.1 and 6.7. An ephemeral source port requests a
    # unicast answer. It also avoids competing with the board's mDNS daemon.
    name = host.split(".")[0].encode()
    return (os.urandom(2) + b"\x00\x00\x00\x01" + bytes(6)
            + bytes((len(name),)) + name + b"\x05local\x00\x00\x1c\x00\x01")


def answers(query, packet, sender):
    """Match Zephyr's echoed question and a live AAAA belonging to the sender."""
    if (sender[1] != 5353 or len(packet) < len(query)
            or packet[:2] != query[:2] or packet[2:6] != b"\x84\x00\x00\x01"
            or packet[12:len(query)].lower() != query[12:]):
        return False
    name = query[12:-4]
    try:
        source = packed(sender[0])
    except ValueError:
        return False
    pos = len(query)
    found = False
    for _ in range(struct.unpack(">H", packet[6:8])[0]):
        # Zephyr points to the name at offset 12. Also accept an uncompressed
        # owner. No arbitrary pointer chasing or unbounded label expansion.
        if packet[pos:pos + 2] == b"\xc0\x0c":
            pos += 2
        elif packet[pos:pos + len(name)].lower() == name:
            pos += len(name)
        else:
            return False
        if pos + 10 > len(packet):
            return False
        kind, cls, ttl, size = struct.unpack(">HHIH", packet[pos:pos + 10])
        pos += 10
        if pos + size > len(packet):
            return False
        if (kind == 28 and cls == 1 and ttl and size == 16
                and packet[pos:pos + size] == source):
            found = True
        pos += size
    return found


class Endpoint:
    def __init__(self, pool, host):
        if not hasattr(pool, "AF_INET6"):
            raise RuntimeError("Install board firmware with IPv6 sockets")
        self.pool = pool
        self.host = host
        self.mdns = host.endswith(".local")
        if not self.mdns:
            packed(host)  # Reject a stale configuration before starting Wi-Fi.
        self.udp = None
        self.local = None
        self.buffer = bytearray(512)

    def _socket(self, local):
        udp = self.pool.socket(self.pool.AF_INET6, self.pool.SOCK_DGRAM)
        try:
            # RP2 lwIP needs an explicit IPv6 bind. Use the station's own
            # link-local address to select the Wi-Fi interface for ff02::fb.
            udp.bind((local, 0))
            udp.settimeout(2)
            return udp
        except Exception:
            udp.close()
            raise

    def _read(self, udp):
        if hasattr(udp, "recvfrom_into"):  # CircuitPython socketpool
            n, peer = udp.recvfrom_into(self.buffer)
            return bytes(self.buffer[:n]), peer
        return udp.recvfrom(len(self.buffer))

    def _discover(self, local):
        query = question(self.host)
        udp = self._socket(local)
        try:
            udp.sendto(query, MDNS)
            reply, peer = self._read(udp)
            if answers(query, reply, peer):
                return peer[0].split("%")[0]
            raise OSError("Invalid mDNS answer")
        finally:
            udp.close()

    def open(self, local):
        if self.udp is not None and self.local == local:
            return
        self.close()
        if not local:
            print("Waiting for station IPv6")
            raise OSError("IPv6 not ready")
        if self.mdns:
            print("mDNS AAAA", self.host)
            host = self._discover(local)
        else:
            host = self.host
        self.remote = packed(host)
        self.peer = (host, COAP_PORT)
        self.local = local
        self.udp = self._socket(local if self.remote[:2] == b"\xfe\x80" else "::")
        print("CoAP IPv6", host)

    def send(self, packet):
        self.udp.sendto(packet, self.peer)
        data, peer = self._read(self.udp)
        try:
            valid = peer[1] == COAP_PORT and packed(peer[0]) == self.remote
        except ValueError:
            valid = False
        if not valid:
            raise OSError("Wrong peer")
        return data

    def close(self):
        if self.udp is not None:
            self.udp.close()
            self.udp = None
        self.local = None
