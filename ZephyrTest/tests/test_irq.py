"""Checks for the GIGA's optional, serial-only interrupt sampler."""
import contextlib
import io
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import MagicMock, patch

APP = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(APP / "tools"))
import irq_probe


class IrqProbe(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cc"), "Requires a native C compiler")
    def test_samples(self):
        with TemporaryDirectory() as temp:
            exe = Path(temp) / "irq.exe"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I",
                            APP / "src", APP / "tests/irq_samples.c", "-o", exe], check=True)
            subprocess.run([exe], check=True)

    @unittest.skipUnless(irq_probe.IMAGE.exists(), "Build firmware first")
    def test_direct_vector(self):
        from elftools.elf.elffile import ELFFile
        layout, functions = irq_probe.read_map(irq_probe.IMAGE)
        with irq_probe.IMAGE.open("rb") as stream:
            vectors = ELFFile(stream).get_section_by_name("rom_start").data()
            self.assertEqual(struct.unpack_from("<I", vectors, 4 * (16 + 55))[0], layout[0])
        self.assertEqual(irq_probe.locate(layout[0] & ~1, functions), "tim7_probe_isr+0x0")
        flags = (irq_probe.IMAGE.parent / ".config").read_text().splitlines()
        self.assertIn("CONFIG_ZERO_LATENCY_IRQS=y", flags)
        self.assertIn("CONFIG_ZERO_LATENCY_LEVELS=1", flags)

    def serial_run(self, layout=(0x103, 0x500), samples=9980):
        port = MagicMock()
        port.read_until.side_effect = [
            b"unrelated startup text\r\n", b"IRQ test v8.5 / start\r\n",
            b"Map isr=0x103 end=0x500\n", b"Baseline ms=10000 frames=82\n",
            b"TIM5 Hz=240000000 irqs=4000\n", b"Sampled ms=10010 frames=83\n",
            b"TIM5 Hz=240000000 irqs=4400\n", f"TIM7 samples={samples} overdue=30\n".encode(),
            b"Late #1 thread vector=0 irq=-1 samples=30 basepri=30 worst_us=32000 pc=0x108\n",
            b"End j\n"]
        text = io.StringIO()
        with contextlib.redirect_stdout(text):
            irq_probe.run(port, layout, [(0x100, 16, "wait_for_event")])
        port.write.assert_called_once_with(b"j")
        return text.getvalue()

    def test_lookup(self):
        text = self.serial_run()
        self.assertIn("wait_for_event+0x8", text)
        self.assertNotIn("unrelated", text)
        self.assertNotIn("wait_for_event", self.serial_run((0x103, 0x900)))
        self.assertEqual(irq_probe.locate(0x110, [(0x100, 16, "test")]), "unresolved")

    def test_absent_observer(self):
        for count in (0, 15000):
            with self.assertRaisesRegex(ValueError, "TIM7"):
                self.serial_run(samples=count)

    def test_timeout(self):
        port = MagicMock()
        with patch.object(irq_probe.time, "monotonic", side_effect=[1, 43]):
            with self.assertRaisesRegex(ValueError, "No complete"):
                irq_probe.run(port, (), [])
