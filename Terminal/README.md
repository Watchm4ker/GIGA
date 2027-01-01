# GIGA two-node terminal

For the camera-off MARS controller and USB logging build, follow [MCP setup](MARS.md).

This Zephyr M7 profile turns the GIGA Display Shield into a local console for **Feather2** (Adafruit ESP32 Feather V2 with CircuitPython) and **PicoW** (Raspberry Pi Pico W with MicroPython). It uses the same GC2145 RGB565 preview, early mesh Wi-Fi join, TIM5 clock, AXI camera DMA and guarded USB-A storage as the [bench image](../ZephyrTest/README.md).

Both nodes find **`giga-terminal.local`** over IPv6 multicast DNS (mDNS). Each node initiates a signed CoAP exchange over IPv6 about every two seconds. The GIGA displays reports, queues one command per board and records confirmations. No address reservation, broker, PC service or extra node libraries are required.

**Upgrading from the first prototype** — Keep `Terminal\private\keys.json` and the working Wi-Fi header. Pull `main`, rerun provisioning without an address, flash the terminal and replace all four files on each node. The updated firmware accepts node reports only on IPv6. Both nodes need the new `giga_net.py`.

## 1. Prepare a local installation

Use a **trusted test LAN** with 2.4 GHz WPA2 Personal. Put all three boards on the same link and allow IPv6 multicast on UDP 5353 and device-to-device UDP 5683. The nodes resolve the GIGA's AAAA record and normally use its link-local address. Leave the mesh's normal Wi-Fi and DHCP settings in place. Some board firmware, particularly the ESP32 [CircuitPython Wi-Fi implementation](https://github.com/adafruit/circuitpython/blob/11.0.1/ports/espressif/common-hal/wifi/__init__.c), can still rely on DHCPv4 during Wi-Fi association. The discovery and node protocols use IPv6. The GIGA retains dual-stack read-only bench diagnostics.

The [provisioner](provision.py) creates a separate random 32-byte authentication key for each board. The keys authenticate reports and commands using HMAC-SHA-256 with fresh nonces. **The traffic is readable on the LAN.** Keep secrets out of messages. Anyone with a copy of a board's key can impersonate that board or send it authenticated replies. HTTP and CoAP status remain public on the LAN. Do not forward ports to the internet. See [protocol and limits](PROTOCOL.md).

For an existing V8.6 workspace, leave the working, ignored `ZephyrTest\arduino_secrets.h` in place. The existing west manifest already includes the crypto modules. For a new workspace, follow the [native Windows setup](../ZephyrTest/README.md) first. Keep the exact checkout name `GIGA`.

Close any serial monitor and run the following in PowerShell. Stop if a command fails.

```powershell
Set-Location N:\Zephyr
git -C .\GIGA fetch origin
git -C .\GIGA switch main
git -C .\GIGA pull --ff-only origin main

$python = 'N:\Zephyr\.venv\Scripts\python.exe'
$board = '.\GIGA\ZephyrTest\tools\board.py'
& $python .\GIGA\Terminal\provision.py
& $python $board build --terminal
```

The provisioner reads simple quoted `SECRET_SSID` and `SECRET_PASS` definitions, with or without `#pragma once`. For a complex C header, append `--prompt` and enter Wi-Fi details privately. The tool leaves the GIGA's existing header alone.

Keep **`Terminal\private`, both build folders and the credentials header private**. The generated packages contain Wi-Fi credentials and one node key each. The GIGA image contains both keys. Back up `private\keys.json` securely. Running the tool again refreshes the packages from source and preserves the keys. With mDNS enabled, a change of address requires no reprovisioning. To rotate both keys, move the whole private directory to secure offline storage, provision again, rebuild and reinstall all three boards.

## 2. Install the terminal

In VS Code open `N:\Zephyr\GIGA\ZephyrTest`. The tasks beginning with **Terminal** use the new profile. The default build shortcut still builds the bench image. The terminal uses `ZephyrTest\build-terminal`, separate from `ZephyrTest\build`.

Check for `Image OK` before flashing. Flashing replaces the running M7 application. Keep the GIGA's stock Arduino bootloader. Connect USB-C to the PC, close the monitor, double-tap **RST** and leave BOOT0 alone. Run the following from the same PowerShell window.

```powershell
& $python $board dfu
& $python $board flash --terminal
```

The uploader rebuilds, checks the selected profile, M7 vectors, size and ELF against the binary, and requires one Arduino DFU device. If DFU fails, follow the [WinUSB instructions](../ZephyrTest/README.md#5-install-with-the-arduino-dfu-bootloader). To restore the bench application double-tap RST and run `& $python $board flash`.

The panel can remain blank for up to 12 seconds during early Wi-Fi. Expect two offline cards, `GIGA-TERMINAL.LOCAL` and a live camera preview. Use `n` on USB-C at 115200 baud to check `join=0 link=1`, `listeners=4/4`, an `IPv6-LL` address and `joined6=1`. The separate `IPv6` field shows the first preferred non-link-local address when available. If the GIGA loses its Wi-Fi link, restore the network and reset the GIGA. This prototype retains the bench firmware's single early join.

## 3. Install the two nodes

Back up any startup programs already on the boards. Deploy the **contents** of each generated folder to the root of that board's filesystem. Transfer the startup file last, then reset the board. Keep `keys.json` and `term_keys.h` off both nodes.

| Board | Source under `GIGA\Terminal\private` | Copy first | Copy last |
| --- | --- | --- | --- |
| Feather2 | `Feather2\` | `node_config.py`, `giga_net.py`, `giga_link.py` | `code.py` |
| Pico W | `PicoW\` | `node_config.py`, `giga_net.py`, `giga_link.py` | `main.py` |

**Feather2** uses the original ESP32. Its USB connector provides serial access. A CIRCUITPY drive is not expected. Use [Thonny over serial](https://learn.adafruit.com/welcome-to-circuitpython/the-circuitpy-drive) with the CircuitPython interpreter and Feather2 COM port. Stop the current script, open the Files pane, and upload the files above to `/`. Close the serial connection and reset. Use the [Feather ESP32 V2 build](https://circuitpython.org/board/adafruit_feather_esp32_v2/) if a required module is missing. The node controls the red LED on GPIO13 (`board.LED`). The program supplies its own Wi-Fi settings. Leave any Web Workflow credentials out of the deployment folder.

**Pico W** uses [MicroPython for RPI_PICO_W](https://micropython.org/download/RPI_PICO_W/). Thonny's Raspberry Pi Pico interpreter works for file transfer. Alternatively install [mpremote](https://docs.micropython.org/en/latest/reference/mpremote.html) in the host environment and use the Pico's actual COM port.

```powershell
& $python -m pip install mpremote
$port = 'COM9'   # Replace with the Pico W serial port
Push-Location .\GIGA\Terminal\private\PicoW
& $python -m mpremote connect $port fs cp node_config.py giga_net.py giga_link.py main.py :
Pop-Location
& $python -m mpremote connect $port reset
```

Each board starts with its LED off. Its console should print `mDNS AAAA giga-terminal.local`, `CoAP IPv6` with the discovered address and finally `GIGA online` after a signed exchange. A failed exchange closes the socket and triggers fresh discovery with backoff. If the address appears but authentication never succeeds, verify that both nodes got their own configuration and that the GIGA was built with the matching keys. Edit the tracked [node sources](nodes) and rerun provisioning after source changes.

### If discovery stalls

Check `joined6=1` on the GIGA and make sure the mesh forwards IPv6 multicast between access points. An older runtime may need an update for IPv6 sockets. On Feather2 check `wifi.radio.addresses` after calling [`start_dhcp(ipv6=True)`](https://docs.circuitpython.org/en/latest/shared-bindings/wifi/index.html). On PicoW check [`wifi.ipconfig("addr6")`](https://docs.micropython.org/en/latest/library/network.html). The scripts use the Wi-Fi interface's own link-local address.

To bypass multicast, append the GIGA's unicast IPv6 address from `n` to the provisioning command. For example, if the GIGA reports `fd00::1234`, run `& $python .\GIGA\Terminal\provision.py 'fd00::1234'`. A link-local address such as `fe80::1234` also works on one link. Copy the refreshed `node_config.py` to both nodes and reset them. The GIGA keys stay unchanged. Omit any PC interface suffix on the boards. Rerun without an address to return to mDNS.

On the PC, direct link-local probes **do** need the local network adapter's interface index. Use `Get-NetIPInterface -AddressFamily IPv6` to find the correct index. For example, `& $python .\GIGA\ZephyrTest\tools\probe.py --terminal 'fe80::1234%13'` bypasses discovery. Substitute the actual address and index. The name-based probe prefers an advertised ULA, then a global address or a scoped link-local address.

## 4. Use the console

The highlighted card is the current target. The status row shows uptime, free Python heap in KiB and the reported LED state. A command waits for the next poll and remains pending until the node acknowledges it. USB-C serial accepts single characters.

| Touch | Serial | Result |
| --- | --- | --- |
| Feather2 or PicoW card | `1` or `2` | Select the target |
| Ping | `p` | Ask for runtime name, version and fresh diagnostics |
| LED on / LED off | `+` / `-` | Set the onboard indicator and wait for confirmation |
| Serial only | `r` | Print both node records and the latest six events in full |
| Probe | `u` | Check the current drive read-only and enable writes on success |
| Save log | `l` | Export the last 64 events to a new `GIGA###.LOG` file |
| Snap | `s` | Save the latest camera frame to a new `GIGA###.BMP` file |

Logs are held in RAM until manually saved. The newest event is first on the display. Times use GIGA uptime in seconds, with the last five digits on screen. The panel abbreviates long lines. USB exports use chronological order, full timestamps and tab-separated text. Each node contributes a sample on connection, on confirmation and every 30 seconds while online. The local console also retains `i` for devices, `n` for network, `t` for clocks, `h` for heartbeat, `b` for camera byte order and `w` for a storage test. Use the bench firmware for the TIM7 `j` test.

Use a backed-up FAT32 or exFAT drive. GPT, MBR and unpartitioned media follow the same layout checks as the bench image. Probe each new insertion. Leave the drive connected while busy. Each write uses a new name, closes the file, remounts the volume and verifies size and CRC32 on readback. Wait for verification and activity to stop, then power down before removal. On an I/O timeout, check the drive on a PC before retrying.

## 5. First hardware test

1. Confirm the displayed name. Run `& $python .\GIGA\ZephyrTest\tools\probe.py --terminal --diagnose`. This browses DNS-SD over IPv6 and tests HTTP and CoAP status over IPv6. The signed node exchange is checked separately below.
2. Start Feather2 alone. Select its card and tap **Ping**. Expect a Pong showing CircuitPython, then a confirmation. Use `r` to see the full version. Toggle its physical LED.
3. Start PicoW. Verify the second card separately and check its LED. With both boards online, use `1+` followed by `2-`. Confirm that only Feather2 is lit. Swap the states.
4. Unplug one node. After 10 seconds it should show offline. The other board and camera should keep running. Reconnect it and verify automatic registration.
5. Probe a USB drive, save the log and take a snapshot. Verify both files on the PC. For a load check use `& $python .\GIGA\ZephyrTest\tools\probe.py --terminal --clock --rounds 60` while the nodes are active.

## Host validation

The Linux host checks use disposable keys. Run these from the repository root with Python 3.12, a C compiler and OpenSSL development headers. The optional MicroPython Unix executable enables an additional live UDP client test. The full storage tests require the west modules, dosfstools and exfatprogs.

```sh
python -m unittest discover -s Terminal/tests -v
python -m unittest discover -s ZephyrTest/tests -v
```

The C tests share the firmware session and renderer, with an OpenSSL substitute for the hardware crypto adapter. The board entry tests emulate the two GPIO and socket APIs. Physical display, radio, GPIO and drive operation with this profile still require the hardware checks above.

The first prototype passed 57 bench tests and 11 terminal tests, including a UDP exchange with the MicroPython 1.29.0 Unix port. Both generated packages compiled with the corresponding CircuitPython 11.0.1 and MicroPython 1.29.0 cross-compilers. A separate Zephyr Cortex-M7 QEMU check exercised the actual PSA adapter with simulated entropy and exchanged signed frames with both Python identities over a virtual serial link. Both simulated LEDs were acknowledged. The GIGA build uses the STM32 entropy driver.

The IPv6 revision passed 59 bench and 15 terminal tests on the host. The MicroPython Unix test sends an AAAA query and signed CoAP reports over IPv6 loopback with a simulated mDNS reply. Both generated packages passed the cross-compilers. Live multicast on the mesh remains a hardware check.

With test credentials, the M7 IPv6 terminal build used 751,484 of 786,432 flash bytes and 410,997 of 524,288 internal RAM bytes. These are linker figures. Runtime stack peaks and sustained performance on the three physical boards remain to be measured.
