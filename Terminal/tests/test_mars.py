"""Host interop with a sibling Interstate-75w checkout on the mars-mcp branch."""
import ctypes as ct
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import unittest

APP = Path(__file__).resolve().parents[1]
SIM = APP.parents[1] / "Interstate-75w"


@unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("cc") and
                     (SIM / "apps/mars_wifi.py").exists(), "Linux, OpenSSL and simulator required")
class Mars(unittest.TestCase):
    def test_panel_and_signed_commands(self):
        sys.path.insert(0, str(SIM))
        self.addCleanup(sys.path.remove, str(SIM))
        from apps.mars_wifi import Server
        from apps.mars import MARS
        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        (folder / "term_keys.h").write_text(
            "static const uint8_t node_keys[3][32] = {{1}, {2}, {3}};\n")
        library = folder / "mars.so"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-DGIGA_MARS",
                        "-shared", "-fPIC", "-I", folder, "-I", APP / "src",
                        APP / "tests/host.c", APP / "src/session.c", APP / "src/dashboard.c",
                        APP / "src/mars_wire.c", "-o", library, "-lcrypto"], check=True)
        lib = ct.CDLL(str(library))
        lib.layout_check.restype = ct.c_bool
        self.assertTrue(lib.layout_check())
        lib.mars_transact.argtypes = [ct.c_int, ct.c_char, ct.c_char_p]
        lib.mars_transact.restype = ct.c_bool
        listener = socket.socket()
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        server = Server(listener, bytes([3]) + bytes(31), None)
        server.arena = MARS()
        self.addCleanup(server.close)
        stop = threading.Event()

        def service():
            while not stop.wait(0.001):
                server.service()

        thread = threading.Thread(target=service)
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(stop.set)
        for key, state in [(b"m", b"RUN"), (b"a", b"PAUSED"),
                           (b"m", b"PAUSED"), (b"g", b"RUN")]:
            with socket.create_connection(listener.getsockname()) as sock:
                line = ct.create_string_buffer(96)
                self.assertTrue(lib.mars_transact(sock.fileno(), key, line))
                self.assertTrue(line.value.startswith(state + b" C0 W"))
