# Validation record

This is an experimental M7 test image. The [bench procedure](README.md#6-run-the-bench-checks) is the acceptance test for the physical GIGA.

## Verified on the build host

A separate Linux x86-64 workspace was initialized from this manifest using Python 3.12, west 1.5.0, Zephyr 4.5.1 and SDK 1.0.1. Both profiles targeted `arduino_giga_r1/stm32h747xx/m7` with the GIGA Display Shield. The numbers below are linker allocations in bytes. They do not measure runtime stack and heap peaks.

| Configuration | Flash of 786,432 | Internal RAM of 524,288 | SDRAM of 8,388,608 |
| --- | ---: | ---: | ---: |
| No secrets header | 721,088 | 229,613 | 1,382,400 |
| Test SSID and dummy passphrase | 726,904 | 236,141 | 1,382,400 |

Both images started at `0x08040000` and passed the vector and ELF-to-binary checks. A full build reported one unused local variable, `errors`, in upstream `drivers/sdhc/sdhc_stm32.c` with logging disabled. The Windows x64 dfu-util archive's hash, filename and extraction were checked on Linux. No board was flashed.

All 29 host tests passed for both v6 images. The tools tests use loopback TCP and UDP peers for IPv4 and IPv6 and mock the uploader. They check the probe client, counters, DFU identity, ambiguous targets and damaged images. They do not exercise the Zephyr radio or server.

The radio tests check the generated device tree for the SDMMC1 radio and clock divisors, confirm that the startup hooks and timing adapter survived linking and compare the embedded CYW4343W firmware, 1DX NVRAM and regulatory data with their sources. These hooks depend on the pinned Zephyr SD stack and Infineon driver. Recheck them when updating the manifest.

The [word transfer simulation](tests/radio_nvram.c) models the 45-byte firmware tail and the 634-byte configuration. It injects transport failures at every word and mismatches at every byte, including the padding. It also checks complete corruption, partial words, invalid ranges, cleanup failure, and preservation of the four-byte NVRAM length field. It reproduces the v5 counts with a repeated final word and distinguishes this case from zero-filled reads. It passed with AddressSanitizer and UndefinedBehaviorSanitizer.

For v6 the ELF and configuration checks confirm polling, the SDMMC FIFO hook and the actual firmware tail statistics. The linked M7 code calls the hook in both the bulk and short FIFO read routines. A separate simulation checked 823 blocks, corrupt bytes at the beginning, 512-byte and 32 KiB boundaries and the end, and a failed read at offset 32768. It also tested 1–1024 byte FIFO reads, a wrapping count, missing and extra words, and exclusion of a second controller.

A separate offline build used the Murata text checked out by Git with `core.autocrlf=true`. This increased the file from 634 to 674 bytes. The [pinned WHD reader](https://github.com/zephyrproject-rtos/hal_infineon/blob/eae914ed1ad0b54af28191d13da9b8e98fb5cb2b/whd-expansion/WHD/COMPONENT_WIFI5/resources/resource_imp/whd_resources.c#L262-L281) replaces LF with NUL and leaves CR in the fields. With build-time LF normalization the entire offline flash image was byte-identical to the LF build. All 29 tests passed again. The v3 log did not record the input size, so it cannot establish which line endings were present.

An ELF check verifies that TinyUSB's driver table calls the transfer guard and that the control, mass storage and data buffers are 32-byte aligned in AXI SRAM. Separate local simulations exercised a short data transfer, bad status, wrong direction, command failure, disconnection, timeouts in each USB phase, and a late completion after lockout. A simulated SDIO transport checked the radio hooks with lengths 1 through 1024, the two pinned resource sizes, all 256 high-byte patterns of the R5 status, response type restoration and interruption without a retry. These simulations do not model hardware timing or the radio's memory interface.

Eight SDK tests cover flat and nested installations, repeated setup, partial bundles, a registered SDK, conflicting directories and missing compiler output. They simulate Windows installer calls. The SDK 1.0.1 Windows archive and its setup arguments were checked separately. On Linux, the recovery test started with the minimal bundle already extracted under `sdk/zephyr-sdk-1.0.1`, finished the ARM toolchain installation and repeated `resume`. The offline build then selected that SDK and passed the image checks. A second run with an empty `sdk` parent also installed successfully and reused the SDK on retry.

The media tests compile the firmware's partition parser, filesystem adapter and pinned FatFs with a file-backed disk. They check that the initial probe makes no writes, verify a test file and two different snapshot filenames, compare partition metadata before and after and run the filesystem checker in read-only mode.

| Filesystem | Layout | Logical sector bytes | Allocation unit |
| --- | --- | --- | --- |
| exFAT | GPT | 512, 2048, 4096 | Default and 32 KiB at 512, otherwise 128 KiB |
| exFAT | MBR | 512, 1024, 4096 | Default at 512, otherwise 128 KiB |
| exFAT | Unpartitioned 64 GiB sparse image | 512 | 128 KiB |
| FAT32 | MBR and GPT | 512 | Default |

Both 512-byte and 4096-byte GPT tests include corrupt primary and backup headers and tables, differing GPT headers, protection flags, multiple data partitions, overlap and out-of-range LBAs. The tests check that the firmware refuses to write when the [exFAT volume flags](https://learn.microsoft.com/en-us/windows/win32/fileio/exfat-specification#3113-volumeflags-field) indicate a dirty volume or media failure, when filesystem and USB sector sizes disagree or when the device reports an unsupported sector size.

A separate sparse GPT image matched the reported volume start of 2048, length of 15,708,160 sectors, 512-byte sectors and 32 KiB clusters. The test file and two BMPs passed CRC readback, the GPT metadata was unchanged and `fsck.exfat -n` reported a clean filesystem. This exercises the filesystem adapter without a USB controller.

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

## Observed on the GIGA with v2

The board reported `LCD=0 GT911=0 GC2145=0` and the frame count advanced from 67 to 476. The USB drive passed the GPT exFAT probe. During saving, the old 4-second USB timeout expired and `saved` remained zero. No direction or transfer phase was recorded. The radio controller initialized, then WHD reported `0xffffff8c` and a CMD53 timeout after 417 extended commands. No scan took place.

## Observed on the GIGA with v3

The LCD, GT911 and GC2145 initialized. Live MSB-first frames advanced from 215 at 27 seconds to 430 at 42 seconds. Touch events remained at zero during the sample.

USB-A reported `DMA=1 write-limit=1 sector`. The GPT exFAT drive at LBA 2048 had 15,708,160 sectors, 512 bytes per sector and 32 KiB clusters. Both `GIGA000.TST` (CRC32 `5b67bcfd`) and `GIGA000.BMP` (CRC32 `1aa9c186`) passed readback and `saved` reached 2. Each new camera image will have its own checksum. Preserve the v3 USB settings for further testing.

At 12 MHz WHD acknowledged 421,421 firmware bytes and zero NVRAM bytes. A 512-byte function 1 block write timed out after 10,000 ms (`CMD53/-116`). This is consistent with the first NVRAM chunk. The v3 counters did not identify the failed resource directly. The failure occurred before any network scan.

## Observed on the GIGA with v4

At 12 MHz the board reported 4,714 CMD52 and 829 CMD53 requests with no reported transport errors. WHD reported 421,421 firmware bytes and 634 configuration bytes written. The first CMD52 readback differed and the application returned `WHD_WLAN_SDIO_ERROR` (`0x020007f3`). The remaining 633 bytes were never checked. The log cannot distinguish a write problem from a read problem or rule out a card status error. The radio failed before scanning.

## Observed on the GIGA with v5

WHD reported 421,421 firmware bytes written, 848 CMD53 calls, zero reported SDIO errors and `FW tail CMD53/4 phase=mismatch verified=2/45`. There were 43 mismatches from offset zero. The 43 unmatched payload bytes account for all mismatches, so the three zero-fill bytes matched. Verification stopped startup with `0x020007f3` before NVRAM and before the scan.

The pinned firmware tail has one zero byte. Repeating its final padded word would match payload offsets 26 and 44 and the three fill bytes. This reproduces the totals, while an all-zero read gives one payload match and 44 mismatches. The v5 counters do not prove what was returned or whether the write or read failed.

## Still to verify

- Native Windows tool installation, VS Code task execution, WinUSB and DFU handoff to USB serial.
- Actual GT911 coordinates, panel orientation, GC2145 clock and signal polarity, correct colour order and stable frame capture.
- On a cold boot and after reset, check `GIGA radio v6`, `SDMMC1 polling`, `FW tail`, `FW blocks`, `NVRAM` and any FIFO, R5 or CMD53 errors. Check association, DHCP, IPv6, DNS-SD and sustained requests while capturing and saving frames. Measure whether polling has a noticeable effect on frame rate.
- Confirm the saved files on a PC after reconnecting the drive. The GIGA readback can include data still in the drive's cache. Other flash drives and native Zephyr FAT32 writes still need separate hardware checks.

A working Arduino/Mbed configuration is documented in [the board notes](../AGENTS.md). Zephyr uses different drivers. Results for one runtime do not establish hardware compatibility for the other.
