"""Run in the ZephyrTest folder after a build. No serial port or board required."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from threading import Thread
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import board
import probe


class Guard(unittest.TestCase):
    def test_dfu_identity(self):
        good = 'Found DFU: [2341:0366] ver=0200, devnum=1, cfg=1, intf=0, alt=0, name="Flash"\n'
        board.one_giga(good + good.replace("alt=0", "alt=1"))
        for bad in ["", good + good, good.replace("2341:0366", "0483:df11"),
                    good.replace("alt=0", "alt=1"), good.replace("Found DFU", "Found Runtime")]:
            with self.assertRaises(SystemExit):
                board.one_giga(bad)

    def test_flash_arguments(self):
        # Never invoke an actual uploader here.
        listing = type("Listing", (), {"stdout": "Found DFU: [2341:0366] alt=0,",
                                      "check_returncode": lambda self: None})()
        with patch.object(board, "build", return_value="test.bin"), \
             patch.object(board, "dfu_tool", return_value="uploader"), \
             patch.object(board.subprocess, "run", return_value=listing) as cmd:
            board.dfu(True)
            self.assertEqual(cmd.call_args.args[0],
                             ("uploader", "-d", ",2341:0366", "-a", "0", "-s",
                              "0x08040000:leave", "-D", "test.bin"))

    @unittest.skipUnless((board.OUT / "zephyr.bin").exists(), "Build firmware first")
    def test_image(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            for name in [".config", "zephyr.bin", "zephyr.elf"]:
                shutil.copy(board.OUT / name, root)
            binary = board.check_image(root)
            original = binary.read_bytes()
            for broken in [b"", original + bytes(board.END - board.START),
                           struct.pack("<II", 0x24001000, 0x08000001) + original[8:],
                           original[:-1] + bytes([original[-1] ^ 1])]:
                binary.write_bytes(broken)
                with self.assertRaises(SystemExit):
                    board.check_image(root)
            binary.write_bytes(original)
            (root / ".config").write_text("CONFIG_USE_DT_CODE_PARTITION=y\n")
            with self.assertRaises(SystemExit):
                board.check_image(root)

    def test_tasks(self):
        tasks = json.loads((board.APP / ".vscode/tasks.json").read_text())["tasks"]
        for task in tasks:
            self.assertTrue((board.APP / task["args"][0]).exists())
            if task.get("group", {}).get("isDefault"):
                self.assertEqual(task["args"][1], "build")


@unittest.skipUnless(board.local_sdk() or shutil.which("cc"), "Requires a C compiler")
class WifiHeaders(unittest.TestCase):
    def setUp(self):
        ctx = self.enterContext
        root = Path(ctx(TemporaryDirectory())) / "Workspace with spaces"
        self.app = root / "ZephyrTest" / "arduino_secrets.h"
        self.ref = root / "GigaCamera" / self.app.name
        self.app.parent.mkdir(parents=True)
        self.ref.parent.mkdir()
        ctx(patch.object(board, "APP", self.app.parent))
        if not board.local_sdk():
            ctx(patch.object(board, "sdk_path", return_value=root))
            ctx(patch.object(board, "compiler", return_value=shutil.which("cc")))
        self.sample = (b'#ifndef WIFI_TEST_H\n#define WIFI_TEST_H\n'
                       b'#define SECRET_SSID "fixture-name"\n'
                       b'#define SECRET_PASS "fixture-key"\n#endif\n')
        self.app.write_bytes(self.sample)

    def compare(self, reference=None, fail=False):
        messages = io.StringIO()
        with redirect_stdout(messages), redirect_stderr(messages):
            if fail:
                with self.assertRaises(SystemExit) as exc:
                    board.check_wifi(reference)
                messages.write(str(exc.exception))
            else:
                board.check_wifi(reference)
        output = messages.getvalue()
        self.assertNotIn("fixture-", output)
        return output

    def test_same_compiled_strings(self):
        other = self.sample.replace(b"fixture-key", rb'fixture\055" "key').replace(b"\n", b"\r\n")
        self.ref.write_bytes(other)
        self.assertIn("Passphrase matches", self.compare())
        self.assertEqual(self.ref.read_bytes(), other)
        self.assertEqual(self.app.read_bytes(), self.sample)
        self.ref = self.ref.rename(self.ref.parent / "explicit.h")
        self.assertIn("SSID matches", self.compare(self.ref))

    def test_independent_mismatch(self):
        self.ref.write_bytes(self.sample.replace(b"fixture-key", b"fixture-kez"))
        self.assertIn("SSID matches\nPassphrase differs", self.compare(fail=True))
        self.ref.write_bytes(self.sample.replace(b"fixture-name", b"fixture-name "))
        self.assertIn("SSID differs\nPassphrase matches", self.compare(fail=True))

    def test_refuse_unusable_inputs(self):
        self.compare(fail=True)
        self.compare(self.app, fail=True)
        for invalid in (b"short", rb"fixture-\0key", b"fixture-key" * 6, b'fixture-key"'):
            self.ref.write_bytes(self.sample.replace(b"fixture-key", invalid))
            self.compare(fail=True)
        self.ref.write_bytes(self.sample + b'#error "fixture-key"\n')
        self.compare(fail=True)
        self.app.unlink()
        self.compare(fail=True)


class RadioTransport(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cc"), "Requires a native C compiler")
    def test_wlan_join(self):
        with TemporaryDirectory() as tmp:
            exe = Path(tmp) / "test_join.exe"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I",
                            board.APP / "src", board.APP / "tests/radio_join.c", "-o", exe],
                           check=True)
            subprocess.run([exe], check=True)

    @unittest.skipUnless(shutil.which("cc"), "Requires a native C compiler")
    def test_wlan_block_transfers(self):
        with TemporaryDirectory() as tmp:
            exe = Path(tmp) / "test_packets.exe"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I",
                            board.APP / "src", board.APP / "tests/radio_packets.c", "-o", exe],
                           check=True)
            subprocess.run([exe], check=True)

    @unittest.skipUnless(shutil.which("cc"), "Requires a native C compiler")
    def test_firmware_tail_and_nvram(self):
        with TemporaryDirectory() as tmp:
            exe = Path(tmp) / "test_nvram.exe"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I",
                            board.APP / "src", board.APP / "tests/radio_nvram.c", "-o", exe],
                           check=True)
            subprocess.run([exe], check=True)


@unittest.skipUnless((board.OUT / "zephyr.elf").exists(), "Build firmware first")
class Radio(unittest.TestCase):
    def test_sdio_clock(self):
        sys.path.insert(0, str(board.ROOT / "zephyr/scripts/dts/python-devicetree/src"))
        self.addCleanup(sys.path.pop, 0)
        from devicetree import dtlib
        nodes = dtlib.DT(str(board.OUT / "zephyr.dts")).label2node
        self.assertEqual(nodes["board_cdc_acm_uart"].props["tx-fifo-size"].to_num(), 2048)
        bus = nodes["sdmmc1"]
        self.assertIs(nodes["wifi"].parent, bus)
        self.assertEqual(nodes["wifi"].props["status"].to_string(), "okay")
        pll = nodes["pll"].props
        hse = pll["clocks"].to_node().props["clock-frequency"].to_num()
        source = hse * pll["mul-n"].to_num() // pll["div-m"].to_num() // pll["div-q"].to_num()
        self.assertEqual(source // (2 * bus.props["clk-div"].to_num()), 400_000)
        target = bus.props["max-bus-freq"].to_num()
        self.assertEqual(target, 12_000_000)
        self.assertEqual(source % (2 * target), 0)

    def test_radio_image(self):
        from elftools.elf.elffile import ELFFile
        with (board.OUT / "zephyr.elf").open("rb") as f:
            symbols = ELFFile(f).get_section_by_name(".symtab")
            for name in ("giga_sdhc_request", "radio_report", "__wrap_airoc_wifi_power_on",
                         "__wrap_sd_init", "__wrap_sdio_card_init", "__wrap_sdio_init_func",
                         "__wrap_sdio_set_block_size", "__wrap_whd_init",
                         "__wrap_whd_bus_sdio_attach", "__wrap_whd_wifi_on",
                         "__wrap_whd_get_resource_block", "__wrap_whd_bus_transfer_backplane_bytes",
                         "whd_bus_set_backplane_window", "whd_bus_write_backplane_value",
                         "whd_bus_read_backplane_value", "whd_bus_sdio_cmd53",
                         "__wrap_whd_bus_sdio_cmd53", "__wrap_whd_bus_read_frame",
                         "__wrap_whd_wifi_scan", "__wrap_whd_wifi_join",
                         "whd_wifi_join_specific", "__wrap_whd_management_set_event_handler",
                         "join_events", "observe_ap_scan", "observe_join",
                         "whd_chip_get_chip_id", "__wrap_SDMMC_ReadFIFO", "fifo_words"):
                self.assertTrue(symbols.get_symbol_by_name(name), name)
            self.assertEqual(symbols.get_symbol_by_name("wifi_firmware_image_size")[0]["st_value"],
                             421421)
            size = symbols.get_symbol_by_name("wifi_nvram_image_size")[0]["st_value"]
            start = symbols.get_symbol_by_name("wifi_nvram_image_data")[0]["st_value"] - board.START
        image = (board.OUT / "zephyr.bin").read_bytes()
        for label in (b"GIGA radio v9", b"WPA2 vs build", b"End n", b"Heartbeat %s", b"Errors by phase",
                      b"Join mode=", b"Join #"):
            self.assertTrue(label in image, label)
        nvram = (board.ROOT / "modules/hal/infineon/whd-expansion/WHD/COMPONENT_WIFI5/resources"
                 / "nvram/COMPONENT_4343W/COMPONENT_MURATA-1DX/cyw94343cy8cmod.txt")
        self.assertEqual(size, 634)
        self.assertTrue(image[start:start + size] == nvram.read_bytes().replace(b"\r\n", b"\n"))
        blobs = board.ROOT / "modules/hal/infineon/zephyr/blobs/img/whd/resources"
        for path in ("firmware/COMPONENT_4343W/4343WA1.bin",
                     "clm/COMPONENT_4343W/COMPONENT_MURATA-1DX/4343WA1.clm_blob"):
            payload = (blobs / path).read_bytes()
            # Keep both the private image and the vendor data out of failure messages.
            self.assertTrue(len(payload) > 0 and payload in image, path)

    def test_radio_polling_and_tail(self):
        config = (board.OUT / ".config").read_text()
        self.assertIn("# CONFIG_SDHC_STM32_DMA_MODE is not set", config)
        self.assertIn("CONFIG_SDHC_STM32_SDMMC=y", config)
        firmware = board.ROOT / ("modules/hal/infineon/zephyr/blobs/img/whd/resources/"
                                 "firmware/COMPONENT_4343W/4343WA1.bin")
        payload = firmware.read_bytes()
        self.assertEqual(divmod(len(payload), 512), (823, 45))
        tail = payload[-45:]
        repeated = (tail[-1:] + bytes(3)) * 12
        self.assertEqual(tail.count(0), 1)
        self.assertEqual(sum(a == b for a, b in zip(tail, repeated)), 2)
        self.assertEqual(sum(a != b for a, b in zip(tail + bytes(3), repeated)), 43)


@unittest.skipUnless((board.OUT / "zephyr.elf").exists(), "Build firmware first")
class USBHost(unittest.TestCase):
    def test_dma_memory_and_callback(self):
        from elftools.elf.elffile import ELFFile
        with (board.OUT / "zephyr.elf").open("rb") as f:
            symbols = ELFFile(f).get_section_by_name(".symtab")
            for name in ("bounce", "_usbh_epbuf", "_msch_epbuf"):
                buf = symbols.get_symbol_by_name(name)[0]
                self.assertGreaterEqual(buf["st_value"], 0x24000000)
                self.assertLessEqual(buf["st_value"] + buf["st_size"], 0x24080000)
                self.assertEqual(buf["st_value"] % 32, 0)
            # The class callback is a Thumb function pointer in TinyUSB's driver table.
            table = symbols.get_symbol_by_name("usbh_class_drivers")[0]
            hook = symbols.get_symbol_by_name("__wrap_msch_xfer_cb")[0]["st_value"]
            start = table["st_value"] - board.START
            image = (board.OUT / "zephyr.bin").read_bytes()
            self.assertTrue(struct.pack("<I", hook | 1) in image[start:start + table["st_size"]])


class Network(unittest.TestCase):
    def test_bad_counter(self):
        with patch.object(probe, "http", return_value={"uptime_ms": 1, "http": 0}), \
             patch.object(probe, "coap", return_value={"uptime_ms": 2, "http": 0}):
            with self.assertRaises(ValueError):
                probe.exercise("localhost", 1)

    def check_protocols(self, family, host):
        counters = dict(board="GIGA-R1", uptime_ms=1, frames=1, touches=0, mounted=0,
                        saved=0, http=0, coap=0)
        with socket.socket(family, socket.SOCK_STREAM) as tcp, \
             socket.socket(family, socket.SOCK_DGRAM) as udp:
            tcp.bind((host, 0))
            tcp.listen()
            tcp.settimeout(3)
            udp.bind((host, 0))
            udp.settimeout(3)

            def serve():
                for _ in range(3):
                    with tcp.accept()[0] as client:
                        client.settimeout(3)
                        if not client.recv(512).startswith(b"GET / HTTP/1.1"):
                            return
                        body = json.dumps(counters).encode()
                        client.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: " +
                                       str(len(body)).encode() + b"\r\n\r\n" + body)
                        counters["http"] += 1
                    request, address = udp.recvfrom(512)
                    if request[:2] != b"\x44\x01" or request[8:] != b"\xb6status":
                        return
                    udp.sendto(b"\x64\x45" + request[2:8] + b"\xc1\x32\xff" +
                               json.dumps(counters).encode(), address)
                    counters["coap"] += 1

            responder = Thread(target=serve, daemon=True)
            responder.start()
            for i in range(3):
                self.assertEqual(probe.http(host, tcp.getsockname()[1])["http"], i)
                self.assertEqual(probe.coap(host, udp.getsockname()[1])["coap"], i)
            responder.join(timeout=3)
            self.assertFalse(responder.is_alive())

    def test_ipv4(self):
        self.check_protocols(socket.AF_INET, "127.0.0.1")

    @unittest.skipUnless(socket.has_ipv6, "IPv6 not available")
    def test_ipv6(self):
        self.check_protocols(socket.AF_INET6, "::1")


if __name__ == "__main__":
    unittest.main()
