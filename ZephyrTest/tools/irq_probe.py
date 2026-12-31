"""Run the GIGA serial j test and look up sampled code addresses locally."""
import argparse
from pathlib import Path
import re
import time

from elftools.elf.elffile import ELFFile

IMAGE = Path(__file__).resolve().parents[1] / "build/zephyr/zephyr.elf"


def read_map(path):
    with path.open("rb") as stream:
        symbols = ELFFile(stream).get_section_by_name(".symtab")
        if not symbols or not all(symbols.get_symbol_by_name(name) for name in
                                  ("tim7_probe_isr", "camera_dma_poll")):
            raise ValueError("Build the v8.6 test first.")
        layout = tuple(symbols.get_symbol_by_name(name)[0]["st_value"]
                       for name in ("tim7_probe_isr", "__text_region_end"))
        functions = [(s["st_value"] & ~1, s["st_size"], s.name)
                     for s in symbols.iter_symbols() if s["st_info"]["type"] == "STT_FUNC"]
    return layout, functions


def locate(pc, functions):
    for start, size, name in functions:
        if start <= pc < start + size:
            return f"{name}+0x{pc - start:x}"
    return "unresolved"


def run(port, layout, functions):
    port.reset_input_buffer()
    port.write(b"j")
    deadline = time.monotonic() + 40
    started = matched = False
    intervals = timings = cameras = recoveries = 0
    samples = None
    while time.monotonic() < deadline:
        line = port.read_until(b"\n", size=256).decode("ascii", errors="replace").strip()
        if line.startswith("IRQ test "):
            if not line.startswith("IRQ test v8.6 "):
                raise ValueError("The running firmware differs. Flash v8.6 and retry.")
            started = True
        if not started or not line:
            continue
        print(line, flush=True)
        if line == "End j":
            if (intervals, timings, cameras, recoveries) != (2, 2, 2, 2) or samples is None:
                raise ValueError("Incomplete report. Repeat with heartbeat off.")
            if not 0 < samples < 15000:
                raise ValueError("TIM7 had no samples or reached the safety limit.")
            return
        fields = re.fullmatch(r"Map isr=(0x[0-9a-fA-F]+) end=(0x[0-9a-fA-F]+)", line)
        if fields:
            matched = tuple(int(v, 16) for v in fields.groups()) == layout
            if not matched:
                print("Local image layout differs. Keeping raw addresses only.")
        if line.startswith(("Baseline ms=", "Sampled ms=")):
            intervals += 1
            if line.endswith("frames=0"):
                print("No preview progress during this interval.")
        if line.startswith("TIM5 Hz="):
            timings += 1
        if line.startswith("Camera DMA target="):
            cameras += 1
        if line.startswith("Recovery restarts="):
            recoveries += 1
        sample = re.match(r"TIM7 samples=([0-9]+)", line)
        if sample:
            samples = int(sample.group(1))
        pc = re.search(r" pc=(0x[0-9a-fA-F]+)$", line)
        if pc and matched:
            print("  Sampled function", locate(int(pc.group(1), 16), functions), flush=True)
    raise ValueError("No complete v8.6 report within 40 s. Check the port and wait for the preview.")


def main():
    import serial
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="Running GIGA USB-C port, e.g. COM7")
    args = parser.parse_args()
    layout, functions = read_map(IMAGE)
    print("Close the serial monitor. Running two 10 s intervals on", args.port, flush=True)
    with serial.Serial(args.port, 115200, timeout=1, write_timeout=2) as port:
        run(port, layout, functions)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as exc:
        raise SystemExit(f"IRQ test failed. {exc}") from exc
