# Validation record

This is an experimental M7 test image. The [bench procedure](README.md#6-run-the-bench-checks) is the acceptance test for the physical GIGA.

## Verified on the build host

A separate Linux x86-64 workspace was initialized from this manifest using Python 3.12, west 1.5.0, Zephyr 4.5.1 and SDK 1.0.1. Both profiles targeted `arduino_giga_r1/stm32h747xx/m7` with the GIGA Display Shield. The numbers below are linker allocations in bytes. They do not measure runtime stack and heap peaks.

| Configuration | Flash of 786,432 | Internal RAM of 524,288 | SDRAM of 8,388,608 |
| --- | ---: | ---: | ---: |
| No secrets header | 716,628 | 228,909 | 1,382,400 |
| Test SSID and dummy passphrase | 722,456 | 235,437 | 1,382,400 |

Both images started at `0x08040000` and passed the vector and ELF-to-binary checks. A full build reported one unused local variable, `errors`, in upstream `drivers/sdhc/sdhc_stm32.c` with logging disabled. The Windows x64 dfu-util archive's hash, filename and extraction were checked on Linux. No board was flashed.

All 25 host tests passed. The tools tests use loopback TCP and UDP peers for IPv4 and IPv6 and mock the uploader. They check the probe client, counters, DFU identity, ambiguous targets and damaged images. They do not exercise the Zephyr radio or server.

The two radio tests passed for both profiles. They check the generated device tree for the SDMMC1 radio and clock divisors, confirm that the startup hooks and timing adapter survived linking and compare the embedded CYW4343W firmware and Murata 1DX regulatory data with the downloaded files. These hooks depend on the pinned Zephyr SD stack and Infineon driver. Recheck them when updating the manifest.

Eight SDK tests cover flat and nested installations, repeated setup, partial bundles, a registered SDK, conflicting directories and missing compiler output. They simulate Windows installer calls. The SDK 1.0.1 Windows archive and its setup arguments were checked separately. On Linux, the recovery test started with the minimal bundle already extracted under `sdk/zephyr-sdk-1.0.1`, finished the ARM toolchain installation and repeated `resume`. The offline build then selected that SDK and passed the image checks. A second run with an empty `sdk` parent also installed successfully and reused the SDK on retry.

The media tests compile the firmware's partition parser, filesystem adapter and pinned FatFs with a file-backed disk. They check that the initial probe makes no writes, verify a test file and two different snapshot filenames, compare partition metadata before and after and run the filesystem checker in read-only mode.

| Filesystem | Layout | Logical sector bytes | Allocation unit |
| --- | --- | --- | --- |
| exFAT | GPT | 512, 2048, 4096 | Default at 512, otherwise 128 KiB |
| exFAT | MBR | 512, 1024, 4096 | Default at 512, otherwise 128 KiB |
| exFAT | Unpartitioned 64 GiB sparse image | 512 | 128 KiB |
| FAT32 | MBR and GPT | 512 | Default |

Both 512-byte and 4096-byte GPT tests include corrupt primary and backup headers and tables, differing GPT headers, protection flags, multiple data partitions, overlap and out-of-range LBAs. The tests check that the firmware refuses to write when the [exFAT volume flags](https://learn.microsoft.com/en-us/windows/win32/fileio/exfat-specification#3113-volumeflags-field) indicate a dirty volume or media failure, when filesystem and USB sector sizes disagree or when the device reports an unsupported sector size.

## Repeat the host tests

From `ZephyrTest` after building, Windows can run the board-independent Python tests with

```powershell
..\..\.venv\Scripts\python.exe .\tests\test_sdk.py -v
..\..\.venv\Scripts\python.exe .\tests\test_tools.py -v
```

The optional full suite uses Linux with `cc`, `dosfstools` and `exfatprogs` on PATH, the same west modules and a completed build. Use a filesystem that supports sparse files for the temporary directory and a version of `mkfs.exfat` with `--sector-size` (tested with exfatprogs 1.2.9). The suite creates disposable images and never opens a physical drive.

```bash
../../.venv/bin/python -m unittest discover -s tests -v
```

## Still to verify

- Native Windows tool installation, VS Code task execution, WinUSB and DFU handoff to USB serial.
- Actual GT911 coordinates, panel orientation, GC2145 clock and signal polarity, correct colour order and stable frame capture.
- On the previous image, `n` reported `No Wi-Fi interface` on the user's GIGA. Check the new `GIGA radio v2`, `Startup` and `SDIO` lines on a cold boot and after reset. Verify early connection to the WPA2 mesh, DHCP and sustained IPv6 traffic, DNS-SD and repeated requests during concurrent capture and writes.
- USB-A power, TinyUSB enumeration, writes and safe readback on real drives. The readback checks data returned by the drive. A controller can cache writes, so also verify the files after reconnecting the drive to a PC.

A working Arduino/Mbed configuration is documented in [the board notes](../AGENTS.md). Zephyr uses different drivers. Results for one runtime do not establish hardware compatibility for the other.
