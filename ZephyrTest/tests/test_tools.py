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
from unittest.mock import MagicMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import board
import probe


class Guard(unittest.TestCase):
    def test_terminal_requires_provisioning(self):
        with TemporaryDirectory() as folder, patch.object(board, "APP", Path(folder) / "ZephyrTest"), \
             patch.object(board, "sdk_path", return_value=Path(folder)), patch.object(board, "west") as west:
            board.APP.mkdir()
            (board.APP / "arduino_secrets.h").touch()
            with self.assertRaisesRegex(SystemExit, "provision.py"):
                board.build(terminal=True)
            west.assert_not_called()

    @unittest.skipUnless((board.TERMINAL_BUILD / "zephyr/zephyr.bin").exists(), "Build terminal first")
    def test_separate_profiles(self):
        out = board.TERMINAL_BUILD / "zephyr"
        board.check_image(out, terminal=True)
        with self.assertRaisesRegex(SystemExit, "profile"):
            board.check_image(out)
        if (board.OUT / "zephyr.bin").exists():
            with self.assertRaisesRegex(SystemExit, "profile"):
                board.check_image(board.OUT, terminal=True)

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
    def test_reference_timer(self):
        from elftools.elf.elffile import ELFFile
        sys.path.insert(0, str(board.ROOT / "zephyr/scripts/dts/python-devicetree/src"))
        self.addCleanup(sys.path.pop, 0)
        from devicetree import dtlib
        nodes = dtlib.DT(str(board.OUT / "zephyr.dts")).label2node
        ref = nodes["clock_ref"]
        self.assertIs(ref.parent, nodes["timers2"])
        for label in ("timers1", "pwm1", "timers2", "clock_ref"):
            self.assertEqual(nodes[label].props["status"].to_string(), "okay")
        rcc = nodes["rcc"].props
        pll = nodes["pll"].props
        hse = pll["clocks"].to_node().props["clock-frequency"].to_num()
        sysclk = hse * pll["mul-n"].to_num() // pll["div-m"].to_num() // pll["div-p"].to_num()
        cpu = sysclk // rcc["d1cpre"].to_num()
        self.assertEqual(cpu, 480_000_000)
        self.assertEqual(rcc["d2ppre1"].to_num(), 2)
        timer_hz = cpu // rcc["hpre"].to_num()  # APB1 /2 doubles back for TIM2
        self.assertEqual(timer_hz, 240_000_000)
        self.assertEqual(timer_hz // (ref.parent.props["st,prescaler"].to_num() + 1), 1_000_000)
        config = (board.OUT / ".config").read_text().splitlines()
        for flag in ("CONFIG_GIGA_TIM5_CLOCK=y", "CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC=480000000",
                     "CONFIG_SYS_CLOCK_TICKS_PER_SEC=10000", "CONFIG_TICKLESS_KERNEL=y",
                     "CONFIG_TIMER_HAS_64BIT_CYCLE_COUNTER=y", "CONFIG_COUNTER_TIMER_STM32=y",
                     "CONFIG_CORTEX_M_DWT=y"):
            self.assertIn(flag, config)
        self.assertNotIn("CONFIG_CORTEX_M_SYSTICK=y", config)
        with (board.OUT / "zephyr.elf").open("rb") as f:
            symbols = ELFFile(f).get_section_by_name(".symtab")
            for name in ("clock_check_report", "clock_check_read", "arch_timing_counter_get",
                         "counter_stm32_start", "tim5_clock_init", "tim5_clock_report",
                         "sys_clock_cycle_get_32", "sys_clock_cycle_get_64", "sys_clock_elapsed"):
                self.assertTrue(symbols.get_symbol_by_name(name), name)
            self.assertFalse(symbols.get_symbol_by_name("sys_clock_isr"))

    def test_tim5_interrupt(self):
        from elftools.elf.elffile import ELFFile
        sys.path.insert(0, str(board.ROOT / "zephyr/scripts/dts/python-devicetree/src"))
        self.addCleanup(sys.path.pop, 0)
        from devicetree import dtlib
        tree = dtlib.DT(str(board.OUT / "zephyr.dts"))
        timer = tree.get_node("/chosen").props["zephyr,system-timer"].to_path()
        self.assertIs(timer, tree.label2node["timers5"])
        self.assertEqual(timer.props["status"].to_string(), "okay")
        self.assertEqual(timer.props["st,prescaler"].to_num(), 0)
        self.assertEqual(timer.props["interrupts"].to_nums(), [50, 0])
        for child in timer.nodes.values():
            self.assertEqual(child.props["status"].to_string(), "disabled")
        # Zephyr's generated M7 table stores the argument followed by the
        # Thumb handler address for each external IRQ, starting at IRQ 0.
        with (board.OUT / "zephyr.elf").open("rb") as f:
            elf = ELFFile(f)
            symbols = elf.get_section_by_name(".symtab")
            handler = symbols.get_symbol_by_name("tim5_isr")[0]["st_value"]
            table = elf.get_section_by_name("sw_isr_table").data()
            self.assertEqual(struct.unpack_from("<II", table, 50 * 8), (0, handler))

    def test_camera_interrupt(self):
        from elftools.elf.elffile import ELFFile
        sys.path.insert(0, str(board.ROOT / "zephyr/scripts/dts/python-devicetree/src"))
        self.addCleanup(sys.path.pop, 0)
        from devicetree import dtlib
        dcmi = dtlib.DT(str(board.OUT / "zephyr.dts")).label2node["dcmi"]
        self.assertEqual(dcmi.props["interrupts"].to_nums(), [78, 4])
        with (board.OUT / "zephyr.elf").open("rb") as f:
            symbols = ELFFile(f).get_section_by_name(".symtab")
            for call in ("HAL_DCMI_Suspend", "HAL_DCMI_Resume"):
                for name in (call, "__wrap_" + call):
                    self.assertTrue(symbols.get_symbol_by_name(name), name)

    def test_camera_dma(self):
        from elftools.elf.elffile import ELFFile
        sys.path.insert(0, str(board.ROOT / "zephyr/scripts/dts/python-devicetree/src"))
        self.addCleanup(sys.path.pop, 0)
        from devicetree import dtlib
        nodes = dtlib.DT(str(board.OUT / "zephyr.dts")).label2node
        phandle, channel, slot, _, _ = struct.unpack(">5I", nodes["dcmi"].props["dmas"].value)
        self.assertEqual(phandle, nodes["dma2"].props["phandle"].to_num())
        self.assertEqual((channel, slot), (1, 75))
        irqs = nodes["dma2"].props["interrupts"].to_nums()
        self.assertEqual(irqs[::2], [56, 57, 58, 59, 60, 68, 69, 70])
        self.assertEqual(irqs[1::2], [4] + [0] * 7)
        with (board.OUT / "zephyr.elf").open("rb") as f:
            elf = ELFFile(f)
            symbols = elf.get_section_by_name(".symtab")
            table = elf.get_section_by_name("sw_isr_table").data()
            for irq, name in ((56, "dma_stm32_irq_1_0"), (78, "stm32_dcmi_isr")):
                handler = symbols.get_symbol_by_name(name)[0]["st_value"]
                self.assertEqual(struct.unpack_from("<I", table, irq * 8 + 4)[0], handler)
            for name in ("HAL_DCMI_ErrorCallback", "HAL_DCMI_FrameEventCallback",
                         "giga_dcmi_frame", "camera_dma_poll"):
                self.assertEqual(symbols.get_symbol_by_name(name)[0]["st_info"]["bind"],
                                 "STB_GLOBAL", name)
            self.assertFalse(symbols.get_symbol_by_name("giga_dcmi_sync_error"))
            for name, low, high in (("camera_dma_frame", 0x24000000, 0x24080000),
                                    ("queued_frame", 0xC0000000, 0xC0800000)):
                buffer = symbols.get_symbol_by_name(name)[0]
                self.assertEqual(buffer["st_size"], 320 * 240 * 2)
                self.assertEqual(buffer["st_value"] % 32, 0)
                self.assertGreaterEqual(buffer["st_value"], low)
                self.assertLessEqual(buffer["st_value"] + buffer["st_size"], high)

    def test_network_services(self):
        from elftools.elf.elffile import ELFFile
        config = dict(line.split("=", 1) for line in (board.OUT / ".config").read_text().splitlines()
                      if line.startswith("CONFIG_"))
        self.assertGreaterEqual(int(config["CONFIG_ZVFS_POLL_MAX"]), 4)
        self.assertEqual(config["CONFIG_MDNS_RESPONDER_IFACE_LIST"], '""')
        for key in ("MDNS_RESPONDER_RUNTIME_IFACE_CONTROL", "MDNS_RESPONDER_IFACE_POLICY_ALLOWLIST",
                    "MDNS_RESPONDER_DNS_SD", "NET_STATISTICS_DNS", "NET_STATISTICS_PER_INTERFACE"):
            self.assertEqual(config["CONFIG_" + key], "y")
        with (board.OUT / "zephyr.elf").open("rb") as f:
            symbols = ELFFile(f).get_section_by_name(".symtab")
            def address(name):
                return symbols.get_symbol_by_name(name)[0]["st_value"]
            self.assertLessEqual(address("_dns_sd_rec_list_start"), address("giga_http"))
            self.assertLess(address("giga_http"), address("_dns_sd_rec_list_end"))
            if symbols.get_symbol_by_name("poll_errors"):
                self.assertTrue(symbols.get_symbol_by_name("mdns_responder_enable_iface"))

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
        for label in (b"GIGA radio v8", b"End n", b"Heartbeat %s", b"Errors by phase",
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


class ClockCheck(unittest.TestCase):
    def sample(self, sec, requests=0, kernel=1, tim2=1, latency=0.002):
        report = dict(uptime_ms=int(sec * kernel * 1000), http=requests,
                      tim2_us=int(sec * tim2 * 1e6) % 2**32, tim2_rc=0, frames=int(sec * 7))
        return sec - latency / 2, report, sec + latency / 2

    def test_comparison(self):
        with patch("builtins.print"):
            def check(**kwargs):
                return probe.clock_interval("Test", self.sample(0), self.sample(10, 1, **kwargs))
            self.assertIsNone(check())
            self.assertIn("kernel outside", check(kernel=0.502))
            self.assertIn("kernel, TIM2 outside", check(kernel=0.5, tim2=0.5))
            self.assertIn("TIM2 outside", check(tim2=0))
            self.assertIn("inconclusive", check(latency=2))
            # The two endpoint requests account for this difference.
            self.assertIsNone(check(kernel=0.97, latency=0.4))

    def test_wrap_and_restart(self):
        with patch("builtins.print"):
            self.assertIsNone(probe.clock_interval("Wrap", self.sample(4293), self.sample(4303, 1)))
            with self.assertRaisesRegex(ValueError, "restarted"):
                probe.clock_interval("Reset", self.sample(10, 4), self.sample(20, 1))
            with self.assertRaisesRegex(ValueError, "suspended"):
                probe.clock_interval("Stall", self.sample(10), self.sample(5000, 1))

    def test_old_image_and_timer_errors(self):
        for data, error in (({}, "v8.6"), (dict(tim2_us=0, tim2_rc=-19), "unavailable"),
                            (dict(tim2_us=-1, tim2_rc=0), "Invalid TIM2")):
            with patch.object(probe, "http", return_value=data), self.assertRaisesRegex(ValueError, error):
                probe.clock_sample("::1")

    def test_stalled_preview(self):
        with patch("builtins.print") as output:
            first, last = self.sample(10), self.sample(20, 1)
            self.assertIsNone(probe.clock_interval("Quiet", first, last))
            self.assertIn("fps=7.00", output.call_args.args[0])
            last[1]["frames"] = first[1]["frames"]
            self.assertIn("no preview progress", probe.clock_interval("Loaded", first, last))

    def test_loaded_interval_still_runs_on_skew(self):
        samples = [self.sample(i, n, kernel=0.5) for n, i in enumerate((0, 10, 24))]
        with patch.object(probe, "clock_sample", side_effect=samples), \
             patch.object(probe.time, "sleep"), patch.object(probe, "exercise") as load, \
             patch("builtins.print"), self.assertRaisesRegex(ValueError, "Quiet kernel.*Loaded kernel"):
            probe.check_clocks("::1", 20)
        load.assert_called_once_with("::1", 20, verbose=False)

    def test_clock_cli(self):
        with patch.object(sys, "argv", ["probe.py", "--clock", "fe80::1%13"]), \
             patch.object(probe, "check_clocks") as check:
            probe.main()
        check.assert_called_once_with("fe80::1%13", 20)


class Network(unittest.TestCase):
    def test_diagnostics_continue(self):
        address = "192.0.2.42"
        with patch.object(probe, "http", side_effect=TimeoutError("timed out")), \
             patch.object(probe, "coap", return_value={"coap": 1}) as udp, \
             patch.object(probe, "discover", side_effect=ValueError("No PTR")) as dns, \
             patch("builtins.print") as output:
            with self.assertRaisesRegex(SystemExit, "HTTP TCP/80, DNS-SD"):
                probe.diagnose(address)
            udp.assert_called_once_with(address)
            dns.assert_called_once_with(address, "giga-test")
            self.assertTrue(any("CoAP UDP/5683 PASS" in str(c) for c in output.call_args_list))

    def test_discovery_uses_selected_lan(self):
        import zeroconf
        address = "192.0.2.42"
        info = MagicMock(port=80, server="giga-test.local.")
        info.parsed_addresses.return_value = [address]
        with patch.object(probe.socket, "socket") as route, \
             patch.object(zeroconf, "Zeroconf") as zc, \
             patch.object(zeroconf, "ServiceBrowser") as browser:
            route.return_value.__enter__.return_value.getsockname.return_value = ("192.0.2.2", 32000)
            zc.return_value.__enter__.return_value.get_service_info.return_value = info
            def announce(client, service, handlers):
                handlers[0](client, service, "GIGA-Test." + service, zeroconf.ServiceStateChange.Added)
                return MagicMock()
            browser.side_effect = announce
            self.assertEqual(probe.discover(address), address)
            self.assertEqual(zc.call_args.kwargs["interfaces"], ["192.0.2.2"])
            info.parsed_addresses.return_value = ["192.0.2.99"]
            with self.assertRaisesRegex(ValueError, "different board"):
                probe.discover(address)
            def terminal_announce(client, service, handlers):
                handlers[0](client, service, "giga-terminal." + service, zeroconf.ServiceStateChange.Added)
                return MagicMock()
            browser.side_effect = terminal_announce
            info.parsed_scoped_addresses.return_value = ["fe80::abcd%13", "fd00::abcd"]
            info.server = "giga-terminal.local."
            self.assertEqual(probe.discover(None, "giga-terminal"), "fd00::abcd")
            self.assertEqual(zc.call_args.kwargs["ip_version"], zeroconf.IPVersion.V6Only)
            info.parsed_scoped_addresses.assert_called_with(zeroconf.IPVersion.V6Only)
            self.assertEqual(probe.discover("fe80::abcd%13", "giga-terminal"), "fe80::abcd%13")
            info.parsed_scoped_addresses.return_value = [address, "fe80::abcd"]
            with self.assertRaisesRegex(ValueError, "AAAA"):
                probe.discover(None, "giga-terminal")

    def test_terminal_probe_by_name(self):
        with patch.object(sys, "argv", ["probe.py", "--terminal", "--diagnose"]), \
             patch.object(probe, "discover", return_value="fe80::abcd%13") as discover, \
             patch.object(probe, "http") as tcp, patch.object(probe, "coap") as udp, \
             patch("builtins.print"):
            probe.main()
            discover.assert_called_once_with(None, "giga-terminal")
            tcp.assert_called_once_with("fe80::abcd%13")
            udp.assert_called_once_with("fe80::abcd%13")

    def test_terminal_clock_and_direct_ipv6(self):
        with patch.object(sys, "argv", ["probe.py", "--terminal", "--clock", "--rounds", "60"]), \
             patch.object(probe, "discover", return_value="fd00::abcd"), \
             patch.object(probe, "check_clocks") as clocks:
            probe.main()
            clocks.assert_called_once_with("fd00::abcd", 60)
        with patch.object(sys, "argv", ["probe.py", "--terminal", "fe80::abcd%13"]), \
             patch.object(probe, "discover") as discover, patch.object(probe, "exercise") as run:
            probe.main()
            discover.assert_not_called()
            run.assert_called_once_with("fe80::abcd%13", 5)
        for bad in ("192.0.2.44", "fe80::abcd", "::ffff:192.0.2.44"):
            with patch.object(sys, "argv", ["probe.py", "--terminal", bad]), \
                 redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                probe.main()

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
