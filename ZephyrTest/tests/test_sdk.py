"""Windows SDK layout and recovery checks. No downloads or local toolchain required."""
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import board


class SDK(unittest.TestCase):
    def setUp(self):
        ctx = self.enterContext
        self.root = Path(ctx(TemporaryDirectory())) / "Zephyr"
        self.app = self.root / "GIGA/ZephyrTest"
        self.app.mkdir(parents=True)
        ctx(patch.multiple(board, ROOT=self.root, APP=self.app, WINDOWS=True))
        ctx(patch.object(board.shutil, "which", return_value="7z.exe"))
        self.run_cmd = ctx(patch.object(board, "run"))
        self.west = ctx(patch.object(board, "west"))
        self.flat = self.root / "sdk"
        self.nested = self.flat / "zephyr-sdk-1.0.1"
        self.alternate = self.root / "zephyr-sdk-1.0.1"

    def bundle(self, path, installed=True):
        (path / "cmake").mkdir(parents=True)
        (path / "cmake/Zephyr-sdkConfig.cmake").touch()
        (path / "sdk_version").write_text("1.0.1\n")
        (path / "setup.cmd").touch()
        if installed:
            self.add_compiler(path)

    def add_compiler(self, path):
        gcc = path / "gnu/arm-zephyr-eabi/bin/arm-zephyr-eabi-gcc.exe"
        gcc.parent.mkdir(parents=True)
        gcc.touch()

    def test_old_flat_install(self):
        self.bundle(self.flat)
        self.assertEqual(board.install_sdk(), self.flat)
        self.assertEqual(board.sdk_path(), self.flat)
        self.west.assert_not_called()
        self.run_cmd.assert_not_called()

    def test_existing_sdk_parent(self):
        self.flat.mkdir()
        self.west.side_effect = lambda *args: self.bundle(self.nested)
        self.assertEqual(board.install_sdk(), self.nested)
        self.west.assert_called_once_with("sdk", "install", "--version", "1.0.1",
                                         "--install-base", self.flat, "-t", "arm-zephyr-eabi")
        self.assertEqual(board.install_sdk(), self.nested)
        self.west.assert_called_once()

    def test_resume_extracted_bundle_then_build_lookup(self):
        self.bundle(self.nested, installed=False)
        (self.root / ".west").mkdir()
        (self.root / ".west/config").write_text("[manifest]\npath = GIGA\n")
        script = self.root / "zephyr/scripts/west_commands/sdk.py"
        script.parent.mkdir(parents=True)
        script.touch()
        self.run_cmd.side_effect = lambda *args, **kwargs: self.add_compiler(self.nested)
        with patch.object(board, "install_dfu") as dfu, patch.object(sys, "prefix", "venv"):
            board.setup(resume=True)
            dfu.assert_called_once_with()
        self.assertEqual(board.sdk_path(), self.nested)
        self.assertEqual(board.install_sdk(), self.nested)
        self.run_cmd.assert_called_once_with(self.nested / "setup.cmd", "/t", "arm-zephyr-eabi",
                                            "/h", "/c", cwd=self.nested)
        self.west.assert_not_called()

    def test_nested_complete_beats_incomplete_parent(self):
        self.bundle(self.flat, installed=False)
        self.bundle(self.nested)
        self.assertEqual(board.install_sdk(), self.nested)
        self.run_cmd.assert_not_called()
        self.west.assert_not_called()

    def test_preserve_unusable_nested_directory(self):
        self.nested.mkdir(parents=True)
        marker = self.nested / "keep"
        marker.write_text("existing files")
        self.west.side_effect = lambda *args: self.bundle(self.alternate)
        self.assertEqual(board.install_sdk(), self.alternate)
        self.assertEqual(board.sdk_path(), self.alternate)
        self.assertEqual(self.west.call_args.args[5], self.root)
        self.assertEqual(marker.read_text(), "existing files")
        self.run_cmd.assert_not_called()

    def test_no_move_into_occupied_paths(self):
        self.nested.mkdir(parents=True)
        self.alternate.mkdir()
        with self.assertRaisesRegex(SystemExit, "occupied"):
            board.install_sdk()
        self.run_cmd.assert_not_called()
        self.west.assert_not_called()

    def test_registered_sdk(self):
        other = self.root / "external"
        self.bundle(other)
        result = subprocess.CompletedProcess([], 0, stdout=f"1.0.1:\n  path: {other}\n")
        with patch.object(board.subprocess, "run", return_value=result):
            self.assertEqual(board.sdk_path(), other)

    def test_setup_must_produce_the_compiler(self):
        self.bundle(self.nested, installed=False)
        with self.assertRaisesRegex(SystemExit, "did not produce"):
            board.install_sdk()
        self.west.assert_not_called()


if __name__ == "__main__":
    unittest.main()
