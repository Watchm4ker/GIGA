# Validation record

This is an experimental M7 test image. The [bench procedure](README.md#6-run-the-bench-checks) is the acceptance test for the physical GIGA.

## Verified on the build host

A separate Linux x86-64 workspace was initialized from this manifest using Python 3.12, west 1.5.0, Zephyr 4.5.1 and SDK 1.0.1. Both profiles targeted `arduino_giga_r1/stm32h747xx/m7` with the GIGA Display Shield. The numbers below are linker allocations in bytes. They do not measure runtime stack and heap peaks.

| Configuration | Flash of 786,432 | Internal RAM of 524,288 | SDRAM of 8,388,608 |
| --- | ---: | ---: | ---: |
| No secrets header | 734,864 | 390,837 | 1,228,800 |
| Test SSID and dummy passphrase | 741,744 | 397,365 | 1,228,800 |

Both images started at `0x08040000` and passed the vector and ELF-to-binary checks. A full build reported one unused local variable, `errors`, in upstream `drivers/sdhc/sdhc_stm32.c` with logging disabled. The Windows x64 dfu-util archive's hash, filename and extraction were checked on Linux. No board was flashed.

All 52 host tests passed for each v8.6 build, including an extra offline build with CRLF line endings in the radio configuration. The two offline binaries were byte-identical. The tools tests use loopback TCP and UDP peers for IPv4 and IPv6 and mock the uploader. They check the probe client, counters, DFU identity, ambiguous targets and damaged images. They do not exercise the Zephyr radio or server.

The radio tests check the generated device tree for the SDMMC1 radio and clock divisors, confirm that the startup hooks and timing adapter survived linking and compare the embedded CYW4343W firmware, 1DX NVRAM and regulatory data with their sources. These hooks depend on the pinned Zephyr SD stack and Infineon driver. Recheck them when updating the manifest.

The [word transfer simulation](tests/radio_nvram.c) models the 45-byte firmware tail and the 634-byte configuration. It injects transport failures at every word and mismatches at every byte, including the padding. It also checks complete corruption, partial words, invalid ranges, cleanup failure, and preservation of the four-byte NVRAM length field. It reproduces the v5 counts with a repeated final word and distinguishes this case from zero-filled reads. It passed with AddressSanitizer and UndefinedBehaviorSanitizer.

For v6 the ELF and configuration checks confirm polling, the SDMMC FIFO hook and the actual firmware tail statistics. The linked M7 code calls the hook in both the bulk and short FIFO read routines. A separate simulation checked 823 blocks, corrupt bytes at the beginning, 512-byte and 32 KiB boundaries and the end, and a failed read at offset 32768. It also tested 1–1024 byte FIFO reads, a wrapping count, missing and extra words, and exclusion of a second controller.

The [v8 join test](tests/radio_join.c) feeds 13 synthetic scan records into the firmware callbacks. Four are eligible. It checks selection by RSSI, WPA2-AES retention, buffer reuse, aborted and incomplete scans, callback forwarding and event ordering. It injects a key timeout, clears the simulated driver's flags and checks that two reports retain the same final 12 events. The test passed under AddressSanitizer and UndefinedBehaviorSanitizer. Inspection of the linked M7 image confirmed the calls to the scan, join and event registration wrappers and both WHD join paths. The simulator does not perform an over-the-air join.

The v7 packet test gives the adapter exact-size source and destination buffers from 1 to 2,400 bytes. It checks both directions, byte-mode and backplane bypass, zero padding on TX, bounded RX copies, error propagation without retry and lock failure. It also passed under AddressSanitizer and UndefinedBehaviorSanitizer. The linked M7 image calls the wrappers for CMD53, WHD receive, scan and join.

Separate host simulations exercised the pinned Zephyr SDIO helper with multiblock support and 64-byte blocks. A 100-byte request split at byte 64 with the original adapter. V7 generated one CMD53 for every tested F2 payload size from 1 to 2,400 bytes in both directions. A diagnostic replay with synthetic CMD53 and abort errors checked all 256 high-byte R5 patterns, error attribution, status masking and the retained first and last failures. It does not establish which transfers failed on the GIGA.

A mock console clock checked the default silence, one-shot `i`, `h` on and off, and five-second intervals. The connected, failed join, unavailable radio and offline report simulations reached `End n`. Each group fit within 512 bytes after CRLF conversion, including a simulated mismatch. Test the actual USB scheduling and serial monitor on the board.

A separate offline build used the Murata text checked out by Git with `core.autocrlf=true`. This increased the file from 634 to 674 bytes. The [pinned WHD reader](https://github.com/zephyrproject-rtos/hal_infineon/blob/eae914ed1ad0b54af28191d13da9b8e98fb5cb2b/whd-expansion/WHD/COMPONENT_WIFI5/resources/resource_imp/whd_resources.c#L262-L281) replaces LF with NUL and leaves CR in the fields. With build-time LF normalization the entire offline flash image was byte-identical to the LF build. All 40 tests passed again. The v3 log did not record the input size, so it cannot establish which line endings were present.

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
..\..\.venv\Scripts\python.exe .\tests\test_irq.py -v
..\..\.venv\Scripts\python.exe .\tests\test_tools.py -v
```

The optional full suite uses Linux with `cc`, `dosfstools` and `exfatprogs` on PATH, the same west modules and a completed build. Use a filesystem that supports sparse files for the temporary directory and a version of `mkfs.exfat` with `--sector-size` (tested with exfatprogs 1.2.9). The suite creates disposable images and never opens a physical drive.

```bash
../../.venv/bin/python -m unittest discover -s tests -v
```

## Services v8.1 in Zephyr native simulation

A separate Zephyr 4.5.1 `native_sim/native/64` run used loopback with one interface and the v8 listener code. With the original `CONFIG_ZVFS_POLL_MAX=3`, all four sockets opened and the first poll returned `-1` with `errno=12` (`ENOMEM`). The earlier host tests only exercised the Python client against simulated peers, so they missed this failure.

With the new service code, the test bypassed radio association and ran the real Zephyr socket handlers. Thirty rounds of HTTP and confirmable CoAP over both IPv4 and IPv6 yielded 60 HTTP responses, 60 CoAP acknowledgements and no poll errors. Both mDNS groups showed joined. An IPv4 multicast PTR question from an ephemeral port elicited a 173-byte reply. Python zeroconf decoded the `giga-test._http._tcp.local.` PTR, port 80, `giga-test.local.` target, TXT and address records. A separate simulated incoming query from UDP 5353 incremented DNS RX and TX once each with no drop.

The Python diagnostic also passed against local TCP and UDP peers on temporary ports and an IPv4 loopback zeroconf publisher. These checks do not verify multicast delivery through the physical Wi-Fi radio, Windows adapter or mesh.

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

## Observed on the GIGA with v6

The M7 reported `SDMMC1=0 AIROC=0 iface=1 wifi=1` and `WHD=0x00000000`. Polling at 12 MHz with 4-bit SDIO identified chip 43430 and reported 108,034 FIFO words. The board verified 45/45 tail bytes, 421,376/421,376 block bytes and 634/634 NVRAM bytes. Keep this polling configuration independent of USB-A DMA.

The Wi-Fi indicator stayed amber. There were 134 SDIO errors across 12,070 CMD52 and 2,199 CMD53 attempts, with first R5 status `CMD53 flags=0x0800` and final failure `CMD52/-5`. The v6 output identifies neither the affected function nor the stage. The first 511 bytes through the R5 line plus the initial `C` of the next line filled one 512-byte console buffer. The next heartbeat appeared as `CRun 141s`. The live frame count rose from 1,752 to 1,826 over five seconds. The missing connection report leaves scan and join results unknown.

## Observed on the GIGA with v7

Both `n` reports reached `End n` with the same counters. Chip 43430 initialized with 4-bit SDIO at 12 MHz and verified the firmware tail, all firmware blocks and the 634-byte NVRAM. The board reported zero errors over 12,040 CMD52 and 2,430 CMD53 requests. Function 2 padded 35 reads and 10 writes without errors. WHD reported `ok=75 tag=72 failed=0 other=0`.

The scan succeeded with 13 results and four matches. The join returned `0x02000401` (`WHD_INVALID_JOIN_STATUS`), reported as `join=-11` by AIROC. The board ended at `phase=idle link=0` without addresses or listeners. The two snapshots show one completed attempt. V7 did not record the events needed to identify the reason.

## Observed on the GIGA with v8

After restoring the earlier working local header, the board joined the strongest of five eligible records on channel 2 at −42 dBm. `KEYED` arrived at 2,255 ms and `SET_SSID` completed the join at 2,285 ms with `mask=0x01e`. DHCP and link-local IPv6 succeeded, all four listeners opened and the board answered both IPv4 and IPv6 pings. Requests timed out and DNS-SD discovery did not find the HTTP PTR.

The board recorded 13 CMD52 failures after association. The last was an F1 sleep register read with `rc=-116`. CMD53, R5 and padded transfer errors were zero. All firmware and NVRAM bytes verified. The polling failure was reproducible independently of the SDIO transport.

## Observed on the GIGA with v8.1

The IPv4 diagnostic passed HTTP, CoAP and DNS-SD on the mesh. The reply included both IPv6 addresses. Separate numeric tests succeeded for ten HTTP and ten CoAP requests each over unique-local IPv6 and scoped link-local IPv6. DNS-SD was tested over IPv4.

The combined unique-local IPv6 test passed all 60 HTTP and 60 CoAP rounds. The board reported a live GC2145 preview, 174 touch events, a mounted GPT exFAT volume and one verified save. The serial report showed 6,247 polls without an error. There were 166 post-association CMD52 errors, the last on an F1 sleep register read. No CMD53, R5, padded transfer or WHD read failures were reported.

The PC measured 50.748 s between the two outer HTTP samples and Zephyr uptime advanced by 25.475 s, a ratio of 0.502. The 366 additional frames correspond to approximately 7.21 frames per PC second. Endpoint network latency was not bounded in this first test. The result motivates a separate time reference before changing any system clocks.

## Clock checks on the host with v8.2

The build tests verify TIM2's parent, prescaler and clock tree, the unchanged SysTick and tickless settings, the TIM1 camera PWM and the linked DWT and timer routines. The PC probe tests cover rollover, reset, an unavailable timer, endpoint latency and different rates. A separate loopback run used real sockets and synthetic board clocks, with 20 HTTP/CoAP pairs and three timestamp requests in each run. The IPv6 run flagged the simulated 0.502 kernel rate in both periods. The IPv4 run accepted matching 1.0 rates. Both crossed the simulated TIM2 rollover.

Zephyr 4.5.1 native simulation used the v8.2 service handlers with a fixed TIM2 sample in place of hardware and a loopback interface in place of Wi-Fi. Ten rounds on each IP family produced 20 HTTP and 20 CoAP responses containing the new fields. The mDNS query received a response and the service loop recorded zero poll errors.

## Observed on the GIGA with v8.2

Before the peripherals started, the Wi-Fi wait took 3,391 ms of kernel time and 3,390,495 µs on TIM2. The awake measurement recorded 4,800,452 DWT cycles and 4,800,286 kernel cycles over 10,001 µs on TIM2, consistent with 480 MHz. With the preview running, all 20 HTTP and 20 CoAP requests over IPv6 succeeded.

| Interval | PC seconds | TIM2 seconds | Zephyr seconds | Frames | (TIM2 − Zephyr) per frame |
| --- | ---: | ---: | ---: | ---: | ---: |
| Quiet | 10.153 ± 0.153 | 10.112 | 5.135 | 74 | 67.3 ms |
| Loaded | 16.512 ± 0.075 | 16.473 | 8.180 | 119 | 69.7 ms |

These last two values divide the total time deficit by delivered frames. The v8.2 image did not time the camera handler directly. Both SysTick and DCMI had configured priority 0. In continuous mode the Zephyr DCMI callback suspends capture and can copy 153,600 bytes before resuming it. SysTick cannot interrupt that work at equal priority.

## Camera interrupt test with v8.3

The linked M7 image sets IRQ 78 to priority 4 and keeps SysTick at 0. Disassembly confirmed that the frame callback calls both timing wrappers around the queue and copy operations. The host tests check the generated priorities, the linked HAL symbols and the probe's handling of a stalled preview.

In a separate QEMU experiment on a Cortex-M7 (`mps2/an500`), Zephyr 4.5.1 ran tickless at 10,000 ticks per second with a periodic 1 ms kernel timer. A free-running 25 MHz peripheral timer timed 69 ms in thread context followed by a 69 ms software-triggered interrupt. Alternating the two priorities three times gave these results.

| Preemption priorities (SysTick / test IRQ) | Reference interval | Zephyr uptime gain |
| --- | ---: | ---: |
| 1 / 1 | 138.029 ms | 69–70 ms |
| 1 / 5 | 138.009 ms | 138 ms |

A second run used the v8.3 timing wrappers with a simulated HAL delay and a 1 MHz reference that rolled over during each callback. Over a reference interval of 69,005 µs, Zephyr counted 178 µs at equal priority and 68,993 µs with preemption. An injected suspend error was returned and excluded from the averages. These experiments test timer accounting and instrumentation. The physical camera, bus contention and Wi-Fi were absent.

## Observed on the GIGA with v8.3

The board reported preemption priorities of 1 for SysTick and 5 for DCMI. Across 435 valid camera callbacks, TIM2 averaged 4,902 µs and Zephyr cycles averaged 4,901 µs. The maximum was 5,176 µs with no errors. The mean suspend time rounded down to zero microseconds. The startup wait measured 2,899 ms on Zephyr and 2,898,895 µs on TIM2. Both cycle counters were consistent with 480 MHz during the awake check.

| Interval | PC seconds | TIM2 seconds | Zephyr seconds | Frames | Frames per PC second |
| --- | ---: | ---: | ---: | ---: | ---: |
| Quiet | 10.076 ± 0.076 | 10.110 | 6.454 | 120 | 11.91 |
| Loaded | 16.196 ± 0.067 | 16.155 | 10.110 | 184 | 11.36 |

All 20 HTTP and 20 CoAP requests over IPv6 succeeded. The preview ran faster than v8.2, but the two clock checks still failed. The measured camera callback does not account for the remaining deficit. The exact source of the missing time is unresolved.

## TIM5 clock test with v8.4

The generated device tree assigns the kernel to TIM5 with no other active child. The tests check the linked Zephyr interrupt table at IRQ 50, the timer initialization and both cycle getters. The M7 image keeps camera IRQ 78 at priority 4. Disassembly confirmed that the kernel arms compare channel 1, reads the current count back and announces ticks at 24,000 timer counts per tick. The SysTick driver is absent.

A separate Cortex-M7 QEMU experiment used Zephyr 4.5.1 on `mps2/an500`. Two emulated APB timers supplied a counter and a compare alarm in place of STM32 registers. The harness expressed the source counts at 240 MHz and used the v8.4 generic timer core configuration, cycle getters and delay statistics. A 1 ms periodic kernel timer ran during three alternating pairs of trials. Each trial spent 69 ms in a thread and 69 ms in a software-triggered interrupt.

| Preemption priorities (timer / test IRQ) | Reference interval | Zephyr uptime gain | Peak timer delay |
| --- | ---: | ---: | ---: |
| 1 / 1 | 138.592–138.704 ms | 138–139 ms | 68,415–68,955 µs |
| 1 / 5 | 138.011 ms | 138 ms | 4 µs |

The timer counted elapsed time even in the delayed case. With the periodic timer stopped, a 60-second sleep crossed three simulated 32-bit timer wraps. The reference, uptime and extended cycle count each advanced 60,000 ms. The simulator used a shared clock for this comparison. It cannot verify the STM32 register setup, clock tree, Wi-Fi, USB or camera.

## Observed on the GIGA with v8.4

The 240 MHz TIM5 kernel timer and the 1 MHz TIM2 reference agreed to the displayed millisecond. Both tracked the PC within the measurement bounds. All 20 HTTP and 20 CoAP requests over IPv6 succeeded. The preview continued at nearly the same rate under load, though both rates were lower than in v8.3.

| Interval | PC seconds | TIM2 seconds | Zephyr seconds | Frames | Frames per PC second |
| --- | ---: | ---: | ---: | ---: | ---: |
| Quiet | 10.147 ± 0.147 | 10.126 | 10.126 | 84 | 8.28 |
| Loaded | 15.753 ± 0.064 | 15.695 | 15.695 | 130 | 8.25 |

Each `t` restarts TIM5 statistics. The camera statistics accumulate from boot.

| Window | TIM5 interrupts | At least 1 ms late | Peak delay | Total DCMI callbacks |
| --- | ---: | ---: | ---: | ---: |
| Boot to first report | 8,529 | 63 | 122.561 ms | 127 |
| First to second report | 49,799 | 504 | 128.358 ms | 1,146 |

The second window shows that delays continued after startup. It includes time outside the network test. There were 1,019 more camera callbacks between reports and 214 delivered frames during the PC test. The callback mean was 4.912 ms and the maximum was 5.186 ms. TIM5 had higher preemption priority than DCMI. These measurements alone cannot identify the code that held up the timer or attribute the peak to the network.

## Interrupt delay test with v8.5

The [host tests](tests/test_irq.py) check the direct TIM7 vector in the linked M7 image, [sample accounting](tests/irq_samples.c) across counter wrap, delay thresholds and serial report handling. The lookup test covers a mismatched local image. The diagnostic build reserves priority 0 for TIM7, shifting TIM5 and DCMI to 2 and 6 in both windows.

A separate Cortex-M7 QEMU harness on `mps2/an500` used emulated timers to test the sampling handler. A 32 ms interrupt at the kernel timer's priority produced 31 overdue samples in that handler. A lower-priority interrupt produced zero. A thread holding a Zephyr interrupt lock for 32 ms produced 31 overdue thread samples with BASEPRI set. Masking all interrupts for 32 ms produced a 32,009 µs gap in sampling.

Two consecutive simulated `j` runs completed both windows and recorded 10,040 samples each. Both identified the injected interrupt and locked thread. Replaying a report over a virtual serial port with the matching test ELF resolved both function names. These simulations do not establish the source of the delays on the GIGA.

## Observed on the GIGA with v8.5

| Interval | Elapsed ms | Frames | TIM5 interrupts | At least 1 ms late | Mean of late interrupts | Peak delay |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Baseline | 10,010 | 84 | 4,062 | 41 | 122.297 ms | 122.560 ms |
| Sampled | 10,034 | 82 | 3,984 | 42 | 122.270 ms | 122.461 ms |

TIM7 recorded 10,064 observations with no gaps and a maximum spacing of 999 µs. All 5,107 overdue samples were in vector 72, external IRQ 56, with BASEPRI clear. This is DMA2 stream 0. The v8.5 label incorrectly expected stream 1. The sampler retains one instruction address per context, taken at the greatest observed delay. That address resolved to `HAL_DCMI_Stop+0x68`, the branch polling `DCMI_CR_CAPTURE` in the [STM32H7 HAL](https://github.com/zephyrproject-rtos/hal_stm32/blob/c9550199186236d610092f4005f8c9bae2a6bfcf/stm32cube/stm32h7xx/drivers/src/stm32h7xx_hal_dcmi.c#L467-L506). The other samples identify the IRQ only.

In v8.5 the [Zephyr error callback](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/video/video_stm32_dcmi.c#L64-L89) stops and restarts capture directly. IRQ 56 had the same priority as TIM5. Over the sampled interval the 42 late deliveries account for about 5.14 seconds of accumulated timer delay. This is a measure of lateness. The trace cannot distinguish an overrun leading to a DMA abort from an independent DMA error. The earlier `DCMI callbacks` error count measures only the suspend/resume timing pairs.

## Camera recovery tests with v8.6

The [M7 tests](tests/test_tools.py) check DMA2 stream 0 in the linked interrupt table, both camera priorities, the seven unchanged DMA priorities, the new callback bindings and both 32-byte-aligned frame locations. M7 disassembly shows the DMA error path entering the application callback. The stop and restart calls are in `camera_dma_poll`. The old synchronous error handler was discarded at link time.

The [host simulation](tests/camera_recovery.c) exercises the production callbacks with simulated registers. It rejects frame events during errors, tests a delayed clear over uptime rollover, checks both sets of fault flags and verifies that the stop and restart run outside the ISR. It covers a stuck capture, wrong destination, failed stop and failed restart. It also passed AddressSanitizer and UndefinedBehaviorSanitizer with leak detection disabled.

A separate Zephyr Cortex-M7 QEMU test on `mps2/an500` simulated the camera registers, HAL operations and frame events. It injected 42 faults per ten-second window and held the capture bit for 122 ms each time. All 84 restarts completed, with no TIM5 delays of at least 1 ms. The maximum simulated delay was 2 µs. TIM7 recorded 10,038 samples, zero overdue and zero gaps. The host tool read the report through a virtual serial port. This verifies scheduling in the model. It does not establish which hardware flag starts recovery, how fast the physical GIGA will run or whether the memory change prevents overruns.

## Observed on the GIGA with v8.6

The [camera DMA branch](https://github.com/Watchm4ker/GIGA/commit/6aec3650c7629dff86a5345a0f023159b0f41b10) produced 207 frames in each ten-second interval of the physical IRQ test. TIM5 recorded no delays of 1 ms or more and a 2 µs peak in the sampled interval. All 10,039 TIM7 samples were on time. AXI DMA showed zero faults, discards and recovery restarts.

On the combined run the board mounted a GPT exFAT volume with 512-byte sectors and 128 KiB clusters. The device verified a test file and three BMPs by CRC32. The panel recorded 206 touch events. The quiet interval measured 20.68 fps and the loaded interval 20.69 fps. All 60 HTTP and 60 CoAP requests over IPv6 completed. Both timers tracked the PC at 0.999×. The later TIM5 report showed a 9 µs peak and no delays of 1 ms or more. There were 30 link-phase CMD52 errors, zero CMD53 errors and zero service polling errors. Keep the post-join CMD52 counter under observation.

These are baseline measurements. The [terminal profile](../Terminal/README.md) requires a separate three-board test.

## Still to verify

- Native Windows tool installation, VS Code task execution, WinUSB and DFU handoff to USB serial.
- Panel orientation, touch alignment and camera colour fidelity in the new dashboard.
- Confirm the saved files on a PC after reconnecting the drive. The GIGA readback can include data still in the drive's cache. Other flash drives and native Zephyr FAT32 writes still need separate hardware checks.

A working Arduino/Mbed configuration is documented in [the board notes](../AGENTS.md). Zephyr uses different drivers. Results for one runtime do not establish hardware compatibility for the other.
