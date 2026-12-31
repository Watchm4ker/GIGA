# GIGA R1 WiFi hardware test with Zephyr and VS Code

Start here for a new **native Windows x64** workspace. The application runs on the STM32H747 **M7**. It exercises the GIGA Display Shield, GT911 touch controller, GC2145 camera, onboard Wi-Fi and USB-A storage together. USB-C provides programming and a serial console.

The first milestone is a moving cyan bar and a reply to the serial command `i`. Then check each peripheral separately before running the combined test. The original Arduino sketches are still in this repository. This build uses upstream Zephyr directly. You can leave the Arduino IDE, Mbed installation, Raspberry Pi and WSL out of this setup.

**Camera timing test v8.3** builds on [v8.2](https://github.com/Watchm4ker/GIGA/commit/761a08401ee756707fbcd123788979ec7c36c504). During a live preview, TIM2 tracked the PC while Zephyr uptime advanced at half speed. This test lets SysTick interrupt the camera frame handler and measures time inside it. The CPU frequency, kernel tick settings, camera format, radio and storage paths stay the same. For an existing workspace, [update the build](#updating-an-existing-workspace) and run the [clock comparison](#8-compare-the-clocks). See the [measurements](VALIDATION.md#observed-on-the-giga-with-v82).

## 1. Install the Windows tools

Use a regular PowerShell terminal. Start in a short, writable path outside OneDrive and outside any other west workspace. The examples use `C:\z`. A folder such as `D:\g` works too. Allow several gigabytes for the SDK and dependencies.

```powershell
winget install Microsoft.VisualStudioCode
winget install Kitware.CMake Ninja-build.Ninja oss-winget.gperf Python.Python.3.12 Git.Git oss-winget.dtc wget 7zip.7zip
```

Close PowerShell and VS Code, then reopen PowerShell so they see the updated PATH. Check that each of these runs.

```powershell
py -3.12 --version
git --version
cmake --version
ninja --version
dtc --version
gperf --version
code --version
```

The [Zephyr Windows guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html) covers manual alternatives. Use the workspace commands below for this project. A separate `west init` from the generic guide would create a competing workspace.

## 2. Create the workspace

The repository supplies the [west manifest](../west.yml). It pins Zephyr 4.5.1 and TinyUSB 0.20.0 and selects the Zephyr modules used here. The first setup downloads Infineon's CYW4343W firmware and Murata 1DX regulatory data. Review the [Infineon firmware terms](https://github.com/zephyrproject-rtos/hal_infineon/blob/eae914ed1ad0b54af28191d13da9b8e98fb5cb2b/zephyr/blobs/license.txt) before fetching or redistributing firmware.

Use a **new, empty** directory. Keep the checkout name `GIGA`. These commands use the virtual environment directly, so no PowerShell execution-policy change is needed.

```powershell
New-Item -ItemType Directory -Path C:\z
Set-Location C:\z
git clone --branch zephyr-v8-camera-timing https://github.com/Watchm4ker/GIGA.git GIGA
py -3.12 -m venv .venv
.\.venv\Scripts\python.exe .\GIGA\ZephyrTest\tools\board.py setup
```

Wait for `Setup finished`. The script initializes west from the local manifest, updates modules, installs the build requirements and Python network tools, fetches two Wi-Fi resources, and installs Zephyr SDK 1.0.1 with the ARM GNU compiler. West can reuse the same SDK version if already registered. On Windows the script also downloads Arduino's x64 dfu-util 0.11-arduino6 and verifies its SHA-256 against the [Arduino package index](https://downloads.arduino.cc/packages/package_index.json).

| Location | Purpose |
| --- | --- |
| `C:\z\.venv` and `C:\z\.west` | Workspace Python and west configuration |
| `C:\z\zephyr` and `C:\z\modules` | Pinned upstream sources |
| `C:\z\sdk\zephyr-sdk-1.0.1` and `C:\z\dfu` | Fresh toolchain and Windows uploader |
| `C:\z\GIGA\ZephyrTest` | Folder to open in VS Code |

### Resume after an SDK installation error

If setup reached `west sdk install` and failed with `Destination path ...\sdk\zephyr-sdk-1.0.1 already exists`, **keep the SDK, virtual environment and west checkout**. The older script could miss an SDK extracted one level below its expected location.

Open PowerShell at the workspace root containing `GIGA` and `.venv`. Run these commands one at a time. Stop if any command fails.

```powershell
git -C .\GIGA pull --ff-only
.\.venv\Scripts\python.exe .\GIGA\ZephyrTest\tools\board.py resume
.\.venv\Scripts\python.exe .\GIGA\ZephyrTest\tools\board.py build
```

`resume` skips the earlier module, Python package and radio firmware downloads. It checks `sdk` and `sdk\zephyr-sdk-1.0.1` for a usable ARM compiler. If the SDK bundle is present without the toolchain, it runs the bundle's installer. An occupied, unusable SDK directory is left intact. The helper can use `zephyr-sdk-1.0.1` at the workspace root as a fallback. On Windows it also finishes dfu-util setup. Look for `Setup finished` followed by `Image OK`. These commands leave the board untouched.

For errors **before** the SDK step or after changing the manifest, fix the reported issue and run the full `setup` command again. Keep `.west` in place.

## 3. Choose offline or Wi-Fi testing

For a first offline test, skip the copy below. The display, touch, camera and storage checks run without credentials. Network services require the local file.

For a combined test, from `C:\z` create the file once. Edit only the ignored copy in VS Code.

```powershell
Set-Location C:\z\GIGA\ZephyrTest
if (!(Test-Path .\arduino_secrets.h)) {
    Copy-Item .\arduino_secrets.example.h .\arduino_secrets.h
}
git check-ignore arduino_secrets.h
code .
```

For offline testing, just run `Set-Location C:\z\GIGA\ZephyrTest` and `code .`. Open that exact folder for the bundled tasks to appear. Install Microsoft's **C/C++** extension if you want IntelliSense. The first build generates `build/compile_commands.json`. Skip automatic CMake configuration and kit selection. The [VS Code tasks](.vscode/tasks.json) call the project Python and west directly.

In `arduino_secrets.h` set `SECRET_SSID` and `SECRET_PASS` to C string literals for a **2.4 GHz WPA2-Personal** network. Use 1–32 bytes for the SSID and 8–63 for the passphrase. Escape quotes and backslashes. The test looks only in this app folder, so an older sketch's private header stays separate. The Wi-Fi country in [prj.conf](prj.conf) defaults to Canada. Set `CONFIG_WHD_WIFI_COUNTRY` for the actual operating country before building.

**Keep the local header and all build outputs private.** The passphrase goes into the compiled firmware. Neither the terminal nor the diagnostic endpoints prints it. Use a trusted test LAN with no public exposure. HTTP and CoAP here are unauthenticated, read-only health checks. They expose counters, never images, file contents or remote control. Disable port forwarding and avoid exposing this test through globally routed IPv6. mDNS is discovery only.

## 4. Build without touching the board

Press **Ctrl+Shift+B** to run **GIGA - Build**. The first build takes longer than subsequent builds. Look for `Image OK`, the image size and the start address `0x08040000`. The MCU can remain unplugged.

The equivalent PowerShell command, from `C:\z\GIGA\ZephyrTest`, is

```powershell
..\..\.venv\Scripts\python.exe .\tools\board.py build
```

The target is `arduino_giga_r1/stm32h747xx/m7` with `--shield arduino_giga_display_shield`. The build produces `build\zephyr\zephyr.elf` and `build\zephyr\zephyr.bin`. The helper checks the board and shield configuration, stack pointer, reset vector and ELF load sections against the binary. It enforces the stock M7 slot from `0x08040000` through `0x080FFFFF`, a maximum of 786,432 bytes. The first 256 KiB are reserved for the Arduino bootloader. The M4 area starts at `0x08100000`.

Use **Terminal → Run Task → GIGA - Clean build** for a new board configuration or stale cache. Adding or removing the local header automatically triggers a clean build. **GIGA - Check image** only checks the existing files.

## 5. Install with the Arduino DFU bootloader

**Flashing replaces the current M7 sketch.** Keep the source and local settings for any firmware you want to restore. This procedure assumes the stock Arduino GIGA bootloader and flash map.

1. Disconnect power. Fit the Display Shield, the [GC2145 camera in the correct orientation](https://docs.arduino.cc/tutorials/giga-display-shield/camera-tutorial/) and the external Wi-Fi antenna. Leave the USB drive out for the first boot.
2. Connect **USB-C** directly to the PC with a data cable. Close any serial monitor. Connect only one GIGA in bootloader mode.
3. Double-tap **RST**. Leave **BOOT0** alone. The [GIGA board guide](https://docs.zephyrproject.org/latest/boards/arduino/giga_r1/doc/index.html) describes the separate STM32 ROM loader and its bootloader overwrite risk.
4. Run **Terminal → Run Task → GIGA - Check DFU**. Look for exactly one `Found DFU: [2341:0366]` entry with `alt=0`. Other alternate settings on the same device are normal. This check does not write.
5. Run **GIGA - Flash M7**. It rebuilds, checks the image and DFU target again, then downloads to internal flash at `0x08040000` with `:leave`. Keep the cable attached through completion. If the board stays in DFU after a completed transfer, press RST once.
6. Run **GIGA - List serial ports**. The running Zephyr USB CDC device can have a different COM number from Arduino. Run **GIGA - Serial monitor**, enter that COM port, and wait up to 20 seconds. The console is 115200, 8N1. Type a single lower-case command. Exit with **Ctrl+]** before flashing again.

Here is the same sequence in PowerShell. Replace `COM7` with the port shown on your PC.

```powershell
$python = '..\..\.venv\Scripts\python.exe'
& $python .\tools\board.py dfu
& $python .\tools\board.py flash
& $python .\tools\board.py ports
& $python .\tools\board.py monitor COM7
```

**If Windows cannot open the DFU device**, double-tap RST and check Device Manager → Properties → Details → Hardware IDs. For `USB\VID_2341&PID_0366` in DFU mode, [dfu-util requires a compatible WinUSB driver](https://dfu-util.sourceforge.net/). If needed, use [Zadig](https://zadig.akeo.ie/) to install WinUSB for that exact DFU interface. Leave the normal USB serial port, storage drive, USB hubs and STM32 ROM loader unchanged. If you see `0483:df11`, release BOOT0, reset normally and double-tap RST again. Never mass erase.

If dfu-util reports a failure **after** `Submitting leave request`, the board may already have restarted. Check for a new serial port and a reply to `i` before retrying. For recovery, double-tap RST and reflash, or upload the previous Arduino M7 sketch from its original environment. The original working camera project is preserved on [usb-exfat](https://github.com/Watchm4ker/GIGA/tree/0daf345c2d140f6ae3c68f8f905997d4cbda307c/GigaCamera).

## 6. Run the bench checks

Wi-Fi scans before joining. V8 selects the strongest eligible mesh node for this boot. The application gives the network worker up to 12 seconds before starting the panel, touch, camera and USB-A host. The screen can remain blank during this interval. Startup messages can precede the serial monitor. The five-second heartbeat is off by default. After the preview starts, type `i` for one status line or `n` for the network report. No Enter key is required.

| Check | Expected result |
| --- | --- |
| Display and SDRAM | Portrait 480 × 800 panel, six bars across the top in red, green, blue, white, black and yellow. A cyan square moves along the bottom. |
| Four indicators | Left to right, green means Wi-Fi associated, touch seen, recent camera frame and USB volume probed. Amber means pending or unavailable. |
| `i` | Uptime increases. LCD, GT911 and GC2145 return `0` on successful initialization. Watch the frame count separately. |
| `h` | Toggle the five-second serial heartbeat. The reply confirms on or off. Reset returns to quiet mode. The display animation and capture run in either mode. |
| Touch | Tap the corners and centre. Look for a magenta marker and changing serial coordinates. The live preview can redraw over a marker. Touch never writes to storage. |
| Camera | Cover and uncover the lens. The centre preview changes, `frames` advances and `i` says `live`. The GC2145 uses I²C address `0x3C` and 320 × 240 RGB565, high byte first. Use `b` to toggle byte order if colours are wrong. |
| `t` | Print the clock settings, interrupt priorities, camera timings, startup interval and a brief awake measurement. See [section 8](#8-compare-the-clocks). |
| `n` | Wait for `End n`. With credentials, look for `up=0 scan=0`, at least one match, `join=0 link=1`, DHCP IPv4, a preferred `fe80::` address and `listeners=4/4`. A dash means no preferred address yet. `-115` means pending or unattempted. A second report is read-only. Reset to retry a failed join. |
| `u` | Insert a backed-up **exFAT** test drive in USB-A. Wait for `detected` and send `u`. Look for `Read-only OK GPT exFAT`, `Read-only OK MBR exFAT` or `Read-only OK unpartitioned exFAT`, followed by the sector and cluster sizes. FAT32 still works with the same commands. |
| `w` | Optional write test independent of the camera. A new `GIGA000.TST` or the next free name is created. Wait for `Readback OK` and CRC32. |
| `s` | Optional snapshot. Requires a fresh camera frame. Wait for `Readback OK GIGA000.BMP` or the next free name. Open the 320 × 240 BMP on the PC and compare it with the preview. |

### Using an existing exFAT drive

Leave the drive formatted as exFAT. The same build includes exFAT and FAT32. No extra library or VS Code setting is needed. Set aside any failing drive and copy off important data while it is still readable. Use a healthy, backed-up stick for testing.

1. Connect a single USB mass-storage device directly to USB-A. Run `u` on each insertion. The probe checks the partition map, filesystem and root directory without writing. It can run while Wi-Fi is unavailable.
2. Look for `USB-A v3 DMA=1 write-limit=1 sector`. Check the two size values. The tested drive reported `sector bytes=512 cluster bytes=32768`, a 512-byte logical sector with 32 KiB allocation units. If you see `DMA=0`, save the probe report before attempting any write. The controller is still using its previous transfer path.
3. After `Read-only OK`, send `w` for a new 4 KiB test file. Wait for `Readback OK`. Only then try `s` with the live camera. Wait for the BMP readback, let activity stop, power down and check both files on the PC.

If the probe reports a dirty exFAT volume or media failure, it blocks writes and leaves the flags intact. Preserve the data on a computer before any repairs. For troubleshooting, capture the `USB-A enumerated` line and the full `u` result.

The test supports LUN 0, 512/1024/2048/4096-byte logical sectors and a 32-bit sector count. Supported layouts include one primary MBR data partition, GPT with one unprotected Microsoft Basic Data partition, or a recognizable whole-volume boot sector. The GPT parser checks both headers, both table CRCs, partition bounds and overlap with the selected partition. It skips EFI and reserved partitions. TinyUSB already accounts for the last LBA.

The firmware never formats media. Each insertion needs a successful `u` before a write. Both write tests create new files, close them, remount and compare CRC32 on readback. Leave the drive attached during operations. After the last successful readback, let activity stop and power down before removal. A failed write can leave a partial file. On timeout, reset and inspect the drive on a computer before retrying.

### After a USB timeout

A successful `u` verifies the layout and a root-directory read. A save can still fail while reading metadata, writing, closing or checking the file. After a timeout, further commands are locked out until reset. The older prompt to connect a drive after a timeout was misleading.

- Let activity stop and power down before disconnecting. On a PC, copy important files off the stick. Close open files and run `chkdsk X:` from an elevated terminal with the correct drive letter. This [status check](https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/chkdsk) requests no repairs. A failed save can leave a partial file. Use a different backed-up test stick if errors appear.
- Record the complete `USB-A` lines including `READ10` or `WRITE10`, logical block number, phase (command, data or status), file operation and elapsed milliseconds. The firmware does not automatically retry an uncertain write.
- The [pinned TinyUSB 0.20.0 host driver](https://github.com/hathach/tinyusb/blob/3af1bec1a9161ee8dec29487831f7ac7ade9e189/src/portable/synopsys/dwc2/hcd_dwc2.c#L885-L918) samples transmit FIFO space once before queuing multiple packets. The v3 build requests internal DMA on USB-A to bypass this loop, limits each write command to one logical sector and checks each transfer phase. The command deadlines are 4 seconds for reads and 10 seconds for writes. The earlier log cannot establish which phase stalled.

### Updating an existing workspace

Keep the local credentials header and existing SDK. If `n` reported `No Wi-Fi interface` or `AIROC=-11` with `wifi=0`, the scan and join have not run. The v2 result `stage=whd-on WHD=0xffffff8c` together with `last=CMD53/-116` identifies a timeout waiting for [SDIO transfer completion](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/sdhc/sdhc_stm32.c#L1646-L1661). The two numbers encode the same error. Keep the mesh settings unchanged.

For an existing workspace at `N:\Zephyr`, close the monitor and keep your working ignored `ZephyrTest\arduino_secrets.h`. Fetch and switch to the camera timing branch the first time. If already on that branch, use `git -C .\GIGA pull --ff-only` instead. No west update or new library is required.

```powershell
Set-Location N:\Zephyr
git -C .\GIGA fetch origin
git -C .\GIGA switch --track origin/zephyr-v8-camera-timing
.\.venv\Scripts\python.exe .\GIGA\ZephyrTest\tools\board.py clean-build
```

Check the `GIGA 1DX NVRAM` build line for `embedded=634 bytes`. With Windows line endings you may see `input=674`. The build removes the extra carriage returns from a private build copy. No Git settings or west module files need changing.

After `Image OK`, follow [section 5](#5-install-with-the-arduino-dfu-bootloader) to flash the M7 and reconnect the monitor. For clock testing, continue at [section 8](#8-compare-the-clocks). For a radio-only check, leave USB-A empty. Once the preview starts, type `n` and save the report through `End n`. If the join is pending, wait 10 seconds and send `n` again. A reset starts a new scan. Startup diagnostics work even on an offline build. If the v8 banner is missing, verify that you flashed the rebuilt image and opened the correct COM port.

| Report | What to check |
| --- | --- |
| `Services v8.1` | On a connected board, `polls` should advance while `errors=0 last_errno=0`. `accepted` counts TCP accepts. `datagrams` counts UDP receives on the CoAP sockets. Compare these with the successful `HTTP` and `CoAP` reply counters. |
| `mDNS` | Look for `enable=0 joined4=1 joined6=1`. These show the runtime enable result and local group memberships. `DNS rx`, `tx` and `drop` are cumulative interface DNS statistics, including other LAN queries. |
| `GIGA radio v8` | `SDMMC1=0 AIROC=0` means the SDIO controller and radio driver initialized. A positive `iface` is the registered interface index. `wifi=1` means Zephyr recognizes a ready Wi-Fi interface. Association is reported separately by `link`. |
| `Startup` | Last recorded stage of power-up, card detection, function setup, block size or Wi-Fi Host Driver (WHD) startup. If `AIROC=-11`, use `stage`, `function`, `rc` and the hexadecimal `WHD` result to narrow down the failure. `function=-1` means no specific SDIO function applies. |
| `SDMMC1 polling` | Check the negotiated bus width (normally 4), WHD chip ID (expected 43430 on a 1DX) and number of 32-bit FIFO reads. A chip ID of zero can mean startup stopped before the firmware request. |
| `FIFO word count` | Appears if the driver returned success but read a different number of words than requested. The application stops that transfer with an I/O error. |
| `WHD confirmed bytes` | Expect `firmware=421421 nvram=634`. These count acknowledged writes. Use the next three lines to check readback. |
| `FW tail CMD53/4` | Expect `phase=done verified=45/45 rc=0x00000000`. A failure here leaves both later checks at `not-started`. |
| `FW blocks` | Expect `phase=done verified=421376/421376`. This checks 823 complete 512-byte blocks against the embedded image. On a mismatch, the verified count is the first differing offset. On a read error it is the start of the failed block. |
| `NVRAM CMD53/4` | Expect `phase=done verified=634/634 rc=0x00000000`. If all three checks pass with `wifi=0`, the next step is to trace the rest of WHD startup. |
| `WHD scan-start` and `join` | These are the original Infineon return codes. Scan start success (`0x00000000`) means the request was accepted. Check `Wi-Fi scan` for completion. If Zephyr reports `join=-11`, capture the WHD join code, `pending` or `not-started`. |
| `Join mode` | `specific` uses the selected BSSID and channel. `ssid` uses the standard join. `candidates` counts eligible scan records. Channel, RSSI in dBm and advertised WHD security flags describe the strongest candidate. `ms` measures the join call, including any driver timeout. |
| `Join #` | The last 12 events appear in time order. Each line includes milliseconds from the start of the join, the event, WHD status and reason, and the driver's join flags after processing the event. |
| `F2 padded` | Counts WLAN reads and writes that needed a final partial block. `errors` counts failed padded calls. `WHD reads` separates successful reads (including credit updates), empty or invalid headers (`tag`), SDIO receive failures and other WHD failures. |
| `Failures` and `Errors by phase` | Totals since boot. `abort` is a subset of failed CMD52 requests. `R5` overlaps the command counts. Each failed request belongs to the active phase when issued. `boot` includes WHD startup and `idle` includes a stopped worker or offline run. |
| `Before R5` and `First R5` | Previous command and first flagged response. `0x0800` is a general SDIO error. F0 is bus control, F1 is backplane access and F2 carries WLAN packets. A four-byte F2 read can be a frame header. A failed F0 abort can follow a failed read. |
| `Last extended` and `Last error` | The final CMD53 failure is shown separately when the last error was a different command. Check direction, function, mode, length, phase, status and elapsed milliseconds. `f2-offset` means a nonzero F2 offset. No command data or packet contents are printed. |
| `SDIO` | `target` is the requested clock at the end of card initialization. CMD5 queries the radio, CMD52 accesses registers and CMD53 transfers data. Counts include failed attempts. The expected CMD8 probe timeout is excluded. |
| `Wi-Fi` | `up` reports interface activation, `scan` reports discovery and `join` reports association. `seen` counts scan result events and `matches` counts those with the configured SSID. Check `link` for current association. If `wifi=0` the worker stops before scanning. Save the whole `n` output for troubleshooting. Leave the secrets file and firmware binary private. |

Capture the **whole** `n` report. `not-started` means that stage was never reached. `range` rejects an invalid transfer before any write. `write` and `read` identify the failed operation. `mismatch` means data differed and `padding` means only the alignment bytes differed. For the two `CMD53/4` tests, `verified` counts matching payload bytes, `first-bad` starts at zero within the region and `mismatches` includes padding. On a mismatch, `match-last-write` counts words equal to the final padded write and `zero` counts all-zero words. No radio payload is logged.

### V8 Wi-Fi join

On v7, `scan=0 seen=13 matches=4` confirmed discovery. The [Zephyr AIROC driver](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/wifi/infineon/airoc_wifi.c#L989-L1008) reports `-11` for any failed WHD join. The [WHD status check](https://github.com/zephyrproject-rtos/hal_infineon/blob/eae914ed1ad0b54af28191d13da9b8e98fb5cb2b/whd-expansion/WHD/COMPONENT_WIFI5/src/whd_wifi_api.c#L1886-L1965) returns `0x02000401` (`WHD_INVALID_JOIN_STATUS`) for several combinations of flags. That code alone cannot distinguish a bad passphrase from a link loss or a missing event. Keep the same credentials and mesh settings for this test.

The [v8 join code](src/radio_join.h) selects the highest RSSI among matching 2.4 GHz infrastructure records advertising WPA2-Personal with AES. It passes that BSSID and channel to WHD for one attempt. No BSSID is saved across boots. With an incomplete scan or no eligible record it uses the original SSID-based join. Both paths request WPA2-AES. Neither path retries automatically. The report omits credentials, SSIDs, BSSIDs and event payloads.

Read the `Join #` lines together. The order and availability of events depend on the radio firmware.

- `AUTH` and `ASSOC` describe the initial 802.11 exchange. `PRUNE` means the firmware discarded a candidate. Keep the status and reason numbers.
- `LINK_UP` can precede completion of WPA2. Look for `KEYED`. A subsequent `DEAUTH`, `DISASSOC` or `LINK_DOWN` helps locate a lost link.
- `WAIT_M1`, `WAIT_M3` or `WAIT_G1` with `reason=527` means the supplicant timed out waiting for that key message. WHD adds 256 to supplicant status and 512 to its reason. A timeout alone does not identify the cause.
- For this driver, `mask=0x01e` combines authentication, link, completed key exchange and successful SSID selection. Confirm `WHD ... join=0x00000000` and `join=0 link=1` before troubleshooting DHCP, IPv6 or listeners. The trace never overrides the driver's result.

### V7 console and WLAN transfers

The v6 report reached exactly 512 bytes including CRLF and the first `C` of `CMD53 failure`. The [CDC ACM console](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/subsys/usb/device_next/class/usbd_cdc_acm.c#L1141-L1171) can discard output once the current transmit buffer fills. The next buffer is assigned by delayed USB work. V7 prints connection status first, allows 8 ms for USB work between groups and provisions four buffers. Flow control stays off so an unplugged PC cannot stall the application. If `End n` is missing, wait and send `n` again.

The [WHD reference implementation](https://github.com/zephyrproject-rtos/hal_infineon/blob/eae914ed1ad0b54af28191d13da9b8e98fb5cb2b/whd-expansion/WHD/COMPONENT_WIFI5/src/bus_protocols/whd_bus_sdio_protocol.c#L1132-L1162) rounds block counts up. The [Zephyr AIROC adapter](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/wifi/infineon/airoc_whd_hal_sdio.c#L170-L196) passes the exact length to the [SDIO helper](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/subsys/sd/sdio.c#L174-L233). With multiple blocks supported, a 100-byte request can become 64 bytes at offset zero followed by 36 at offset 64.

For WLAN function 2 block requests with a partial last block, [the v7 adapter](src/radio_packets.h) uses one aligned scratch buffer. It writes zero padding or copies back just the requested bytes after a successful read. It preserves the packet length in the frame, leaves F0, F1 and byte mode alone, and returns failures without retry. Both v7 reports showed zero SDIO errors. Association still failed.

### Why v6 uses polling

V5 reported two matching bytes out of 45 and 43 mismatches, including the padding check. The numbers fit a read that returned the last word twelve times. V5 did not record the words, so the cause is open. A repeated word, a corrupt write or a controller error need different follow-up.

In Zephyr 4.5.1 the [STM32 interrupt handler](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/sdhc/sdhc_stm32.c#L2000-L2046) signals the waiting thread on data errors as well as completion. The [DMA path for CMD53](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/sdhc/sdhc_stm32.c#L1633-L1675) copies the receive buffer after that signal without checking the interrupt error. V6 selects [polling](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/sdhc/sdhc_stm32.c#L1413-L1501) for SDMMC1 and checks the actual FIFO word count for each successful CMD53 read. Polling costs CPU time. USB-A retains its separate DMA engine and one-sector write limit.

After verifying the tail, v6 reads back the rest of the firmware while the radio CPU is still held in reset. This takes another 823 block reads and uses one 512-byte scratch buffer. The next step is the 634-byte Murata board configuration in radio RAM. The Wi-Fi scan and network credentials come later.

### Earlier radio settings

The radio keeps the 12 MHz ceiling, 10 µs gap and all 823 full 512-byte firmware writes. For the final fragment and NVRAM it uses [WHD's four-byte backplane accessors](https://github.com/zephyrproject-rtos/hal_infineon/blob/eae914ed1ad0b54af28191d13da9b8e98fb5cb2b/whd-expansion/WHD/COMPONENT_WIFI5/src/bus_protocols/whd_bus_sdio_protocol.c#L948-L1028). These select the 32-bit address window and issue four-byte CMD53 transfers. Each region has a separate readback pass. WHD still selects [where NVRAM and its length word go](https://github.com/zephyrproject-rtos/hal_infineon/blob/eae914ed1ad0b54af28191d13da9b8e98fb5cb2b/whd-expansion/WHD/COMPONENT_WIFI5/src/bus_protocols/whd_bus_sdio_protocol.c#L2196-L2235). CMD52 remains in use for SDIO control and window selection.

[Zephyr's SDIO layer](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/subsys/sd/sdio.c#L93-L149) combines native and SPI response types. The [STM32 error check](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/sdhc/sdhc_stm32.c#L573-L600) matches the whole value. The application passes the native R5 type to SDMMC1 for CMD52 and CMD53, then restores the caller's type. An error that earlier builds missed can now appear in the report.

Both clock rates divide evenly from the GIGA's 240 MHz PLL1Q clock. The pinned [STM32 driver](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/sdhc/sdhc_stm32.c#L1888-L1895) rounds the divider down, so a 25 MHz request could produce 30 MHz. [Arduino's GIGA configuration](https://github.com/arduino/ArduinoCore-zephyr/blob/f07865dd32be28e92ebdc2c90311f7c6b907e98f/variants/arduino_giga_r1_stm32h747xx_m7/arduino_giga_r1_stm32h747xx_m7.conf#L168-L170) also allows 10 µs after an SDIO request for the module's internal sleep clock. This application implements the delay locally because the pinned upstream driver lacks that setting. V6 verified firmware and NVRAM on this board with these settings.

## 7. Verify networking from Windows

In v8, four successful binds gave `listeners=4/4`. Zephyr's [poll limit](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/lib/os/zvfs/Kconfig#L77-L84) defaulted to three entries. Each native socket requesting input [needs one entry](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/subsys/net/lib/sockets/sockets_inet.c#L2039-L2054). The fourth socket made each poll fail with `ENOMEM` and the application silently retried. ICMP echo continued to work in the IP stack. V8.1 raises the limit to eight, checks it at compile time and reports polling errors.

The mDNS responder uses a separate Zephyr socket service. V8.1 enables it on the Wi-Fi interface after association, HTTP bind and the bounded address wait. It reserves additional multicast memberships. This is an independent test of the missing PTR record.

### Quick check

Run `n`, wait for `End n` and note the service counters. In VS Code choose **GIGA - Diagnose services** and enter the IPv4 address shown by `n`. Alternatively, from the workspace root run the following with the board's current IPv4 address.

```powershell
Set-Location N:\Zephyr
.\.venv\Scripts\python.exe .\GIGA\ZephyrTest\tools\probe.py --diagnose 192.0.2.42
```

The diagnostic runs HTTP and CoAP once each, then browses for DNS-SD on the PC interface Windows uses to reach the board. It checks the advertised address against the target. It attempts all three checks even after a timeout. Send `n` again.

| Observation | Next check |
| --- | --- |
| `polls` stays fixed or `errors` increases | Capture `Services v8.1` and `last_errno`. Check that the board is still connected. |
| `accepted` or `datagrams` increases but the matching reply counter stays fixed | Check which protocol failed and save the probe output. |
| Direct checks pass but the PTR is missing | Confirm the displayed PC interface and `joined4=1`. Compare DNS counts before and after the test. |
| No DNS activity | Check the selected LAN adapter and multicast delivery to the GIGA. |
| DNS replies leave the stack but the PC sees no matching instance | Check return multicast delivery, the Windows private-network permissions for Python and the advertised address. Background traffic can also increment the counters. |

### Sustained tests

Keep the serial console open. In a **second** VS Code PowerShell terminal at `C:\z\GIGA\ZephyrTest`, start with the actual IPv4 address from `n`. The addresses below are examples. The host and board must be on the same LAN, with peer traffic allowed.

```powershell
$python = '..\..\.venv\Scripts\python.exe'
& $python .\tools\probe.py 192.0.2.42
& $python .\tools\probe.py giga-test.local
& $python .\tools\probe.py --discover
Get-NetIPInterface -AddressFamily IPv6 | Format-Table ifIndex, InterfaceAlias, ConnectionState
& $python .\tools\probe.py 'fe80::1234:5678:abcd:ef01%12'
```

Use the **PC's** connected LAN interface index after `%`, alongside the board's actual IPv6 address. The index can belong to Ethernet even when the board uses Wi-Fi. Link-local testing does not require an IPv6 Internet connection. A successful IPv4 or hostname request alone does not establish IPv6 reachability.

**GIGA - Probe host** runs the address test. **GIGA - Discover and probe** checks DNS-SD over IPv4 for `giga-test._http._tcp.local.`, verifies the advertised host and port, then tests the discovered address. The hostname test uses Windows name resolution. If numeric requests succeed while discovery fails, check Windows private-network firewall permissions for Python, multicast forwarding on the mesh and client isolation.

By default each sustained test makes five fresh HTTP `GET /` requests on TCP 80 and five confirmable CoAP `GET /status` requests on UDP 5683. Expect JSON and a final `PASS`. The helper checks uptime, request counters and CoAP message IDs and tokens. You can also open [the status page](http://giga-test.local/) repeatedly. To reproduce a heavier workload, run the following while moving the camera, tapping the panel and saving one snapshot.

```powershell
& $python .\tools\probe.py 192.0.2.42 --rounds 30
```

The board passes the combined check when the square keeps moving, the preview stays live, `i` responds and HTTP/CoAP counts advance, the probe finishes and the saved image reads back correctly. Record the first failing step, the `i` and `n` reports and any USB error. Redact addresses if sharing publicly. Never share the secrets header or compiled image.

## 8. Compare the clocks

1. Boot the M7 and wait for the preview. Send `t` once over USB-C. Save the six lines from `Clock v8.3` through `Awake`. Check for `IRQ preempt SysTick=1 DCMI=5` and a nonzero `DCMI callbacks` count. The radio and service banners still say v8 and v8.1. `t` also works offline.
2. Send `n` for the current address. Run **GIGA - Compare clocks** with the board's numeric IPv4 or IPv6 address. For link-local IPv6, include the Windows LAN interface index after `%`. Alternatively use the following PowerShell command from the workspace root, substituting the board's address.
3. Leave the preview running throughout. Keep other activity steady for the first run. The PC pauses its requests for 10 seconds and then sends 20 HTTP/CoAP pairs. The three HTTP samples used to measure the intervals are additional. No file writes are needed.
4. Save the `Quiet` and `Loaded` lines even if the clock test reports a failure. Send `t` again after the run and save the `IRQ` and `DCMI` lines. For a second, longer run, append `--rounds 60`. To compare storage load, follow the USB checks only during that second traffic phase.

```powershell
.\.venv\Scripts\python.exe .\GIGA\ZephyrTest\tools\probe.py --clock 192.0.2.42
```

**Pass criteria.** The kernel and TIM2 should both run close to `1.0x` in both periods. The preview must advance in each period. The probe reports `fps` against PC time. Check for a moving image, an increasing callback count and zero timing errors. The earlier preview averaged about 7.2 frames per real second.

The `IRQ` line reads the active preemption priorities from the processor. Lower numbers take precedence. The device tree keeps camera IRQ 78 and changes its priority from 0 to 4. Zephyr adds a reserved priority level on this build. If SysTick and DCMI still show the same value, verify the flashed image before interpreting the test.

The `DCMI` line summarizes the time between entering [HAL suspend](https://github.com/zephyrproject-rtos/hal_stm32/blob/c9550199186236d610092f4005f8c9bae2a6bfcf/stm32cube/stm32h7xx/drivers/src/stm32h7xx_hal_dcmi.c#L521-L558) and returning from resume in the [continuous frame callback](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/video/video_stm32_dcmi.c#L91-L133). Statistics accumulate since boot. A callback can run without a free output buffer, so its count may exceed delivered frames.

| Field | How to read it |
| --- | --- |
| `callbacks`, `errors` | Valid pairs and skipped pairs. A failed timer read or HAL call skips the pair. Zero valid pairs leaves the averages at zero. |
| `mean_us`, `peak_us` | Mean and maximum elapsed microseconds measured by TIM2, including any nested interrupts. |
| `suspend_us` | Mean time through suspend, which can wait for capture to stop. The remainder includes queue operations, any frame copy and resume. |
| `kernel_us` | Mean for the same interval from Zephyr's cycle counter. Compare with `mean_us` to see if the kernel counts time during camera work. |

TIM2 is a 32-bit counter with no pin output or scheduled alarms. The [clock tree](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/clock_control/clock_stm32_ll_h7.c#L744-L756) gives TIM2 240 MHz with APB1 divided by two. A prescaler of 239 yields a nominal 1 MHz. The M7 and SysTick are configured for 480 MHz and the camera still uses TIM1. TIM2 runs independently of kernel tick accounting but shares the board's clock source. The PC provides the external comparison. Reserve TIM2 for this test on both cores.

`Clock` shows configured frequencies. Expect `TIM2=1000000 Hz rc=0`. `RCC` records the live clock selection and PLL1 dividers. `Early Wi-Fi` compares the startup wait before the panel, camera and USB host start. It can be very short offline. `Awake` compares the M7 DWT cycle count and Zephyr's cycle count against TIM2 during a nominal 10 ms busy wait with interrupts enabled. Divide each cycle count by TIM2 microseconds for cycles per microsecond, nominally about 480. A zero DWT result is inconclusive. Only the local `t` command runs this short test.

| Observed ratios to PC time | Interpretation |
| --- | --- |
| Both near 1.0 | Confirm the preview still advances. Repeat with storage activity and 60 rounds. |
| TIM2 near 1.0, kernel near 0.5 | Compare `kernel_us` with `mean_us`. A large deficit points inside the camera work. If they agree, check for delays elsewhere before changing the camera driver. |
| Both near 0.5 | Check the shared clock source, dividers and an independent wall clock. |
| Only TIM2 disagrees | Inspect its clock selection, prescaler and ownership. |
| A mismatch occurs only with traffic | Compare quiet and loaded readings with and without active USB transfers. Check interrupt latency and timer reloads. |

The PC bounds each sample between sending the request and receiving the reply. `+/-` shows half the resulting timing range. The test flags a difference outside those bounds with a 2% plus 2 ms allowance and marks uncertainty above 5% inconclusive. This screens for large discrepancies. TIM2 rolls over every 71.6 minutes. The probe handles one rollover and rejects intervals that could span a full counter period. Repeat if the board resets or the 32-bit millisecond uptime wraps.

The [pinned SysTick driver](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/drivers/timer/cortex_m_systick.c#L26-L47) describes how multiple wraps during interrupt masking can lose elapsed time. Equal priorities can delay SysTick for an entire frame callback. The [emulator experiment](VALIDATION.md#camera-interrupt-test-with-v83) checks this mechanism. The physical timing test determines whether moving that interrupt resolves the GIGA discrepancy. No scaling factor is applied to the JSON counters, kernel timeouts or log times.

To return to the previous firmware, switch to `zephyr-v8-clock`, run `clean-build` and flash the M7 again.

## Project references

- [Zephyr Display Shield support](https://docs.zephyrproject.org/latest/boards/shields/arduino_giga_display_shield/doc/index.html), [Arduino GIGA camera overlay](https://github.com/arduino/ArduinoCore-zephyr/blob/f07865dd32be28e92ebdc2c90311f7c6b907e98f/variants/arduino_giga_r1_stm32h747xx_m7/arduino_giga_r1_stm32h747xx_m7.overlay) and [Arduino USB host source](https://github.com/arduino-libraries/Arduino_USBHostMbed5/blob/26a190678cf9a93a9ca9b2dfb57cb63a58108ad0/src/targets/TARGET_STM/USBHALHost_STM.h) describe the hardware configuration.
- [Project overlay](app.overlay), [firmware configuration](prj.conf) and [source](src) keep the GIGA-specific changes in the application. TinyUSB handles only USB-A, using the OTG_HS controller's embedded full-speed PHY. USB-C stays with the Zephyr CDC console. FatFs runs on the selected partition.
- [Zephyr SDK](https://docs.zephyrproject.org/latest/develop/toolchains/zephyr_sdk.html) and [VS Code tasks](https://code.visualstudio.com/docs/debugtest/tasks) explain the build tools.
