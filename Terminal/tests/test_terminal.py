"""Exercise the actual node codec and C session/UI over loopback with disposable keys."""
import ctypes as ct
import hmac
import json
import os
from pathlib import Path
import runpy
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, patch

APP = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(APP), str(APP / "nodes")]
import giga_link
import giga_net
import provision

HOST = "giga-terminal.local"
GIGA = "fe80::ab:44"
LOCAL = "fe80::27"
PING, ON, OFF = 1, 2, 3


def response(query, *addresses, ttl=10):
    # Zephyr's legacy answer echoes the ID/question and compresses the owner.
    header = query[:2] + struct.pack(">HHHHH", 0x8400, 1, len(addresses), 0, 0)
    rr = struct.pack(">HHHIH", 0xc00c, 28, 1, ttl, 16)
    return header + query[12:] + b"".join(rr + socket.inet_pton(socket.AF_INET6, ip)
                                         for ip in addresses)


def files(private):
    provision.provision(HOST, 'test "LAN"', 'pass\\test', private)
    keys = json.loads((private / "keys.json").read_text())
    return [bytes.fromhex(keys[name]) for name, _ in provision.BOARDS]


class Packaging(unittest.TestCase):
    def test_isolated_keys_and_refresh(self):
        with tempfile.TemporaryDirectory() as path:
            root = Path(path)
            keys = files(root)
            self.assertNotEqual(*keys)
            self.assertEqual(runpy.run_path(str(root / "PicoW/node_config.py"))["HOST"], HOST)
            provision.provision("fd00::45", "new", "12345678", root)
            for i, (name, entry) in enumerate(provision.BOARDS):
                folder = root / name
                self.assertEqual({f.name for f in folder.iterdir()},
                                 {entry, "node_config.py", "giga_link.py", "giga_net.py"})
                config = {}
                exec((folder / "node_config.py").read_text(), config)
                self.assertEqual(config["KEY"], keys[i])
                self.assertEqual(config["NODE"], i + 1)
                self.assertEqual(config["HOST"], "fd00::45")
                self.assertNotIn(repr(keys[1-i]), (folder / "node_config.py").read_text())
            (root / "keys.json").unlink()
            with self.assertRaises(ValueError):
                files(root)

    def test_destinations(self):
        self.assertEqual(provision.DEFAULT_HOST, HOST)
        self.assertEqual(provision.destination("GIGA-TERMINAL.local."), HOST)
        self.assertEqual(provision.destination("FE80::AB:44"), GIGA)
        for bad in ("192.0.2.44", "fe80::2%13", "router", "bad..local", "giga.example",
                    "::", "::1", "::ffff:192.0.2.44", "ff02::fb"):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                provision.destination(bad)

    def test_header(self):
        with tempfile.TemporaryDirectory() as path:
            h = Path(path) / "secrets.h"
            h.write_text('#pragma once\n#define SECRET_SSID "ab\\"c"\n#define SECRET_PASS "pass\\\\word"\n')
            self.assertEqual(provision.read_wifi(h), ['ab"c', "pass\\word"])
            h.write_text('#define SECRET_PASS BAD\n')
            with self.assertRaises(ValueError):
                provision.read_wifi(h)

    def test_micropython_fallback(self):
        with patch.object(giga_link, "hmac", None):
            for n in (0, 31, 64, 99, 164):
                key, text = os.urandom(32), os.urandom(n)
                tag = hmac.digest(key, text, "sha256")
                self.assertTrue(giga_link._equal(tag, giga_link._mac(key, text)))
                self.assertFalse(giga_link._equal(tag, bytes(32)))


class IPv6(unittest.TestCase):
    def test_legacy_mdns(self):
        query = giga_net.question(HOST)
        self.assertEqual(query[2:], b"\0\0\0\1" + bytes(6) + b"\rgiga-terminal\5local\0\0\x1c\0\1")
        peer = ("FE80:0:0:0:0:0:AB:44", 5353, 0, 13)
        good = response(query, "fd00::45", GIGA)
        self.assertTrue(giga_net.answers(query, good, peer))
        self.assertFalse(giga_net.answers(query, good, (GIGA, 53)))
        self.assertFalse(giga_net.answers(query, good, (LOCAL, 5353)))
        for i in range(len(good)):
            self.assertFalse(giga_net.answers(query, good[:i], peer))
        for bad in (bytes([good[0] ^ 1]) + good[1:], good.replace(b"giga", b"fake"),
                    good.replace(b"\xc0\x0c", b"\xc0\xff"), response(query, GIGA, ttl=0),
                    response(query, "fd00::45"), good.replace(b"\x00\x1c", b"\x00\x01")):
            self.assertFalse(giga_net.answers(query, bad, peer))

    def test_direct_ipv6_peer(self):
        pool = MagicMock()
        udp = pool.socket.return_value
        del udp.recvfrom_into
        endpoint = giga_net.Endpoint(pool, "fd00::123")
        endpoint.open(LOCAL)
        pool.socket.assert_called_once_with(pool.AF_INET6, pool.SOCK_DGRAM)
        udp.bind.assert_called_once_with(("::", 0))
        udp.sendto.assert_not_called()
        udp.recvfrom.return_value = (b"data", ("FD00:0:0:0:0:0:0:123", 5683, 0, 0))
        self.assertEqual(endpoint.send(b"request"), b"data")
        for wrong in (("fd00::123", 55), ("fd00::124", 5683), ("::ffff:192.0.2.1", 5683)):
            udp.recvfrom.return_value = (b"data", wrong)
            with self.assertRaises(OSError):
                endpoint.send(b"request")

    def test_rediscovery_after_loss(self):
        pool = MagicMock()
        udp = pool.socket.return_value
        del udp.recvfrom_into
        hosts = iter([GIGA, "fe80::99"])

        def receive(size):
            request, peer = udp.sendto.call_args.args
            if peer == ("ff02::fb", 5353):
                host = next(hosts)
                return response(request, host), (host, 5353)
            if peer == (GIGA, 5683):
                raise OSError("Lost")
            self.assertEqual(peer, ("fe80::99", 5683))
            raise StopIteration

        udp.recvfrom.side_effect = receive
        endpoint = giga_net.Endpoint(pool, HOST)
        with patch.object(giga_link.gc, "mem_free", return_value=123, create=True), \
             patch.object(giga_link.time, "sleep"), self.assertRaises(StopIteration):
            giga_link.run(1, os.urandom(32), endpoint, lambda state: None, lambda: 0, lambda: LOCAL)
        self.assertEqual(udp.sendto.call_count, 5)  # query, send, retry, query, send


@unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("cc"), "Linux + OpenSSL")
class Terminal(unittest.TestCase):
    def setUp(self):
        private = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.private = private
        self.keys = files(private)
        so = private / "terminal.so"
        subprocess.run(["cc", "-std=c11", "-shared", "-fPIC", "-Wall", "-Wextra", "-Werror",
                        "-I", private, "-I", APP / "src", APP / "src/session.c",
                        APP / "src/dashboard.c", APP / "tests/host.c", "-o", so, "-lcrypto"], check=True)
        self.lib = ct.CDLL(str(so))
        u64, data, length = ct.c_uint64, ct.c_char_p, ct.c_size_t
        self.lib.exchange.argtypes = [u64, data, length, data]
        self.lib.exchange.restype = length
        self.lib.queue_command.argtypes = [u64, ct.c_uint, ct.c_int]
        self.lib.queue_command.restype = ct.c_bool
        self.lib.session_tick.argtypes = [u64]
        self.lib.session_tick.restype = None
        self.lib.dashboard_key.restype = ct.c_char
        self.lib.layout_check.restype = ct.c_bool
        self.now = 42000
        self.traffic = []
        self.leds = [[], []]
        self.nodes = [giga_link.Link(i+1, k, self.send, self.leds[i].append)
                      for i, k in enumerate(self.keys)]

    def send(self, packet):
        out = ct.create_string_buffer(256)
        n = self.lib.exchange(self.now, packet, len(packet), out)
        result = out.raw[:n]
        self.traffic.append((packet, result))
        return result

    def log(self):
        out = ct.create_string_buffer(8192)
        n = self.lib.export_log(out, len(out))
        return out.raw[:n].decode()

    def test_two_nodes_udp_and_controls(self):
        server, client = [self.enterContext(socket.socket(socket.AF_INET6, socket.SOCK_DGRAM))
                          for _ in range(2)]
        server.bind(("::1", 0))
        client.settimeout(1)
        server.settimeout(1)

        def wire(raw):
            client.sendto(raw, server.getsockname())
            packet, peer = server.recvfrom(256)
            server.sendto(self.send(packet), peer)
            return client.recvfrom(256)[0]

        for i, node in enumerate(self.nodes):
            node.send = wire
            self.assertFalse(self.lib.queue_command(self.now, i, ON))
            node.poll(21+i, 140000+i)
            self.assertEqual([self.lib.field(i, k) for k in range(6)], [1, 0, 1, 0, 21+i, 140000+i])
        for i, cmd in ((0, ON), (1, PING), (1, ON), (0, OFF)):
            self.assertTrue(self.lib.queue_command(self.now, i, cmd))
            self.assertFalse(self.lib.queue_command(self.now, i, PING))
            self.assertFalse(self.nodes[1-i].poll(32, 12000))
            self.assertTrue(self.nodes[i].poll(32, 14500))
            self.assertEqual(self.lib.field(i, 3), cmd)
            self.nodes[i].poll(33, 13000)
            self.assertEqual(self.lib.field(i, 3), 0)
        self.assertEqual(self.leds, [[False, True, False], [False, True]])
        self.assertIn("PicoW\tPong", self.log())
        self.assertIn("Feather2\tConfirmed LED off", self.log())
        self.assertTrue(self.lib.layout_check())

    def test_retry_once_and_stale_report(self):
        node = self.nodes[0]
        def lose_first(raw):
            reply = self.send(raw)
            if len(self.traffic) % 2:
                raise OSError("drop")
            return reply
        node.send = lose_first
        node.poll(10, 100)
        self.assertEqual(len(self.traffic), 4)
        self.assertEqual(self.traffic[::2], self.traffic[1::2])
        self.assertEqual(self.lib.field(0, 2), 1)
        old = self.traffic[-1][0]
        self.now += 7000
        self.assertTrue(self.send(old))
        self.now += 3000
        self.lib.session_tick(self.now)
        self.assertFalse(self.send(old))
        self.assertEqual(self.lib.field(0, 0), 0)
        node.poll(11, 100)
        self.assertFalse(self.send(old))
        self.assertEqual(self.lib.field(0, 2), 2)

    def test_expired_challenge(self):
        def stall(raw):
            if self.traffic:
                self.now += 8000
            return self.send(raw)
        self.nodes[0].send = stall
        with self.assertRaises(OSError):
            self.nodes[0].poll(5, 3)
        self.assertEqual(self.lib.field(0, 0), 0)

    def test_dropped_control_and_expiry(self):
        node = self.nodes[0]
        node.poll(0, 0)
        self.assertTrue(self.lib.queue_command(self.now, 0, ON))
        def lose_control(packet):
            result = self.send(packet)
            if packet[17] == 3:
                raise OSError("timeout")
            return result
        node.send = lose_control
        with self.assertRaises(OSError):
            node.poll(10, 1000)
        node.send = self.send
        self.now += 4000
        self.assertTrue(node.poll(14, 123))
        self.assertEqual(self.leds[0], [False, True])
        self.now += 11000
        self.lib.session_tick(self.now)
        self.assertFalse(self.lib.queue_command(self.now, 0, OFF))
        self.assertIn("Command unconfirmed", self.log())
        self.assertFalse(node.poll(25, 123))
        self.assertEqual(self.lib.field(0, 3), 0)

    def test_reject_bad_key_tampering_and_replayed_control(self):
        fake = giga_link.Link(2, self.keys[0], self.send, self.leds[1].append)
        with self.assertRaises(OSError):
            fake.poll(21, 100)
        self.assertFalse(self.lib.field(1, 0))
        node = self.nodes[0]
        node.poll(1, 2)
        self.assertTrue(self.lib.queue_command(self.now, 0, ON))
        def corrupt(request):
            reply = self.send(request)
            if request[17] == 3:
                return reply[:46] + b"\x03" + reply[47:]
            return reply
        node.send = corrupt
        with self.assertRaises(OSError):
            node.poll(3, 4)
        packet, control = self.traffic[-1]
        node.send = lambda raw: control if raw[17] == 3 else self.send(raw)
        with self.assertRaises(OSError):
            node.poll(4, 5)
        self.assertEqual(self.leds[0], [False])
        for bad in (b"", packet[:10], packet[:-1], packet + b"x",
                    packet[:10] + b"X" + packet[11:], packet[:-1] + bytes([packet[-1] ^ 1])):
            self.assertFalse(self.send(bad))
        self.assertFalse(self.send(packet))

    def test_ring_and_buttons(self):
        node = self.nodes[1]
        with self.assertRaises(ValueError):
            node.log("two\nlines")
        for i in range(70):
            node.log("event-%02d" % i)
            node.poll(i, 4096)
        records = self.log().splitlines()
        self.assertEqual(len(records), 64)
        self.assertTrue(records[0].endswith("event-06"))
        self.assertTrue(records[-1].endswith("event-69"))
        for x, y, key in [(20, 80, b"1"), (120, 205, b"2"), (240, 304, b"+"),
                          (360, 302, b"-"), (50, 300, b"p"), (120, 500, b"\0"),
                          (375, 441, b"u"), (360, 498, b"l"), (410, 557, b"s")]:
            self.assertEqual(self.lib.dashboard_key(x, y), key)

    def test_board_entry_points(self):
        # Exercise the board adapters, including each port's different
        # socket receive API, against the real session and generated files.
        peer = (GIGA, 5683)
        for i, (name, entry) in enumerate(provision.BOARDS):
            folder = self.private / name
            config = SimpleNamespace(**runpy.run_path(str(folder / "node_config.py")))
            udp = MagicMock()
            port = MagicMock()
            port.socket.return_value = udp
            lamp = MagicMock()
            pin = MagicMock(return_value=lamp)
            radio = MagicMock(connected=True)
            radio.addresses = []
            radio.start_dhcp.side_effect = lambda **kwargs: setattr(radio, "addresses", [LOCAL])
            radio.ipconfig.return_value = [(LOCAL, 48, 0, 0)]
            radio.isconnected.return_value = False
            radio.status.return_value = 2  # CYW43_LINK_NOIP with link-local IPv6
            station = MagicMock(return_value=radio)
            modules = dict(node_config=config, socket=port, board=SimpleNamespace(LED=13),
                           socketpool=SimpleNamespace(SocketPool=lambda wlan: port),
                           digitalio=SimpleNamespace(DigitalInOut=pin), wifi=SimpleNamespace(radio=radio),
                           machine=SimpleNamespace(Pin=pin), network=SimpleNamespace(WLAN=station))

            def receive(size):
                request, target = udp.sendto.call_args.args
                if target == ("ff02::fb", 5353):
                    return response(request, GIGA), (GIGA, 5353)
                self.assertEqual(target, peer)
                return self.send(request)[:size], peer

            def receive_into(buf):
                raw, address = receive(len(buf))
                buf[:len(raw)] = raw
                return len(raw), address + (0, 2)

            def start(node, key, endpoint, led, seconds, reconnect):
                endpoint.open(reconnect())
                port.socket.assert_called_with(port.AF_INET6, port.SOCK_DGRAM)
                udp.bind.assert_called_with((LOCAL, 0))
                udp.settimeout.assert_called_with(2)
                link = giga_link.Link(node, key, endpoint.send, led)
                link.poll(seconds(), 12000)
                self.assertTrue(self.lib.queue_command(self.now, i, ON))
                self.assertTrue(link.poll(seconds(), 13000))
                self.assertFalse(link.poll(seconds(), 14000))
                self.assertTrue(self.lib.field(i, 1))
                self.assertFalse(self.lib.field(i, 3))

            udp.recvfrom.side_effect = receive
            if i == 0:
                udp.recvfrom_into.side_effect = receive_into
            else:
                del udp.recvfrom_into
            with patch.dict(sys.modules, modules), patch.object(time, "sleep"), \
                 patch.object(time, "ticks_ms", lambda: 100, create=True), \
                 patch.object(time, "ticks_diff", lambda a, b: a-b, create=True), \
                 patch.object(giga_link, "run", side_effect=start):
                runpy.run_path(str(folder / entry))
            if i == 0:
                pin.assert_called_once_with(13)
                self.assertIs(lamp.value, True)
                radio.start_dhcp.assert_called_once_with(ipv6=True)
            else:
                pin.assert_called_once_with("LED", pin.OUT)
                lamp.value.assert_called_with(True)
                radio.connect.assert_not_called()

    @unittest.skipUnless(shutil.which("micropython"), "Optional MicroPython Unix port")
    def test_micropython_udp(self):
        root = self.private / "PicoW"
        shutil.copyfile(APP / "tests/micropython_client.py", root / "udp.py")
        with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as server:
            server.bind(("::1", 0))
            server.settimeout(3)
            with subprocess.Popen(["micropython", "udp.py", str(server.getsockname()[1])],
                                  cwd=root) as child:
                query, peer = server.recvfrom(256)
                self.assertEqual(query[12:], giga_net.question(HOST)[12:])
                server.sendto(response(query, "::1"), peer)
                for i in range(6):
                    raw, peer = server.recvfrom(256)
                    server.sendto(self.send(raw), peer)
                    if i == 1:
                        self.assertTrue(self.lib.queue_command(self.now, 1, ON))
                self.assertEqual(child.wait(timeout=3), 0)
        self.assertIn("PicoW\tConfirmed LED on", self.log())
