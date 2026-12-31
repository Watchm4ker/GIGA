"""Small CoAP client shared by the two test nodes. No inbound command socket."""
import gc
import hashlib
import os
import struct
import sys
import time

try:
    import hmac
except ImportError:
    hmac = None


def _sha256_mac(key, message):
    # RFC 2104 for our fixed 32-byte keys on MicroPython builds without hmac.
    # SHA-256 has a 64-byte input block.
    inner = bytearray(b"\x36" * 64)
    outer = bytearray(b"\x5c" * 64)
    for i in range(32):
        inner[i] ^= key[i]
        outer[i] ^= key[i]
    digest = hashlib.sha256(inner)
    digest.update(message)
    final = hashlib.sha256(outer)
    final.update(digest.digest())
    return final.digest()


def _mac(key, message):
    if hmac is not None and hasattr(hmac, "digest"):
        return hmac.digest(key, message, "sha256")
    return _sha256_mac(key, message)


def _equal(a, b):
    if hmac is not None and hasattr(hmac, "compare_digest"):
        return hmac.compare_digest(a, b)
    if len(a) != len(b):
        return False
    different = 0
    for i in range(len(a)):
        different |= a[i] ^ b[i]
    return different == 0


class Link:
    """send(packet) returns one reply or raises OSError on loss or wrong peer."""

    def __init__(self, node, key, send, set_led):
        if node not in (1, 2) or len(key) != 32:
            raise ValueError("Invalid node configuration")
        self.node = node
        self.key = key
        self.send = send
        self.set_led = set_led
        self.mid = struct.unpack(">H", os.urandom(2))[0]
        self.ack = bytes(8)
        self.led = False
        self.message = b"Boot"
        self.set_led(False)

    def log(self, message):
        """Send up to 48 printable ASCII characters with the next report."""
        text = message.encode()
        if len(text) > 48 or any(b < 32 or b > 126 for b in text):
            raise ValueError("Expected 0-48 printable ASCII bytes")
        self.message = text

    def _post(self, kind, proof, body, reply_len):
        self.mid = (self.mid + 1) & 65535
        match = struct.pack(">H", self.mid) + os.urandom(4)
        header = b"\x44\x02" + match + b"\xb4term\x11\x2a\xff"
        raw = header + bytes((1, kind, self.node)) + proof + body
        request = raw + _mac(self.key, raw)
        expect = b"\x64\x44" + match + b"\xc1\x2a\xff" + bytes((1, kind + 1, self.node)) + proof
        for attempt in range(2):
            try:
                reply = self.send(request)
            except OSError:
                if attempt:
                    raise
                continue
            if (len(reply) == len(expect) + reply_len + 32 and reply.startswith(expect)
                    and _equal(_mac(self.key, reply[:-32]), reply[-32:])):
                return reply[len(expect):-32]
            # Never act on malformed, stale or unsolicited responses.
            raise OSError("GIGA response rejected")
        raise OSError("GIGA timeout")

    def poll(self, seconds, free_bytes):
        nonce = os.urandom(16)
        challenge = self._post(1, nonce, b"", 16)
        body = struct.pack(">IIB", seconds & 0xffffffff, free_bytes, int(self.led))
        control = self._post(3, nonce + challenge, body + self.ack + self.message, 9)
        command, token = control[0], control[1:]
        if command > 3:
            raise OSError("Unexpected control")
        self.message = b""
        if command and token != self.ack:
            if command == 1:
                version = sys.implementation.version
                self.log("Pong %s %d.%d.%d" % (sys.implementation.name, version[0],
                                               version[1], version[2]))
            else:
                self.set_led(command == 2)
                self.led = command == 2
            self.ack = token
            print("Command", ("idle", "ping", "LED on", "LED off")[command])
            return True
        return False


def run(node, key, endpoint, set_led, seconds, reconnect):
    link = Link(node, key, endpoint.send, set_led)
    backoff = 1
    connected = False
    while True:
        try:
            endpoint.open(reconnect())
            gc.collect()
            changed = link.poll(seconds(), gc.mem_free())
            if not connected:
                print("GIGA online")
            connected = True
            backoff = 1
            # A new command gets a prompt confirmation in a fresh exchange.
            time.sleep(0.1 if changed else 2)
        except (OSError, RuntimeError) as exc:
            # The retransmission within a single poll uses the same peer.
            # After a failed poll, discard it and ask mDNS again.
            endpoint.close()
            # Driver exceptions can contain connection details. Only show type.
            print("Retry in", backoff, "s", type(exc).__name__)
            if connected:
                link.log("Reconnected")
            connected = False
            time.sleep(backoff)
            backoff = min(16, backoff * 2)
