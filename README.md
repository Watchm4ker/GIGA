# Arduino GIGA R1 WiFi

## Two-node diagnostic terminal

The [terminal build and installation guide](Terminal/README.md) covers the Zephyr touchscreen console, private provisioning and both test nodes. Select **Feather2** (Adafruit ESP32 Feather V2, CircuitPython) or **PicoW** (Pico W, MicroPython) to inspect uptime and free memory, ping the device and control its LED. Keep the GC2145 preview running while saving snapshots and event logs to USB-A.

Both nodes find `giga-terminal.local` using mDNS and use IPv6 for authenticated CoAP. No address reservation is required. The terminal is an opt-in build. The standard Zephyr build still runs the hardware diagnostics.

## Arduino camera starter

Preview a 320 × 240 RGB565 colour camera feed on the GIGA Display Shield. Tap anywhere to save a frame to a USB drive. The status lines show Wi-Fi, camera and storage activity. Images stay on the device and USB drive.

## Native Zephyr prototype

For a fresh Windows and VS Code workspace, follow the [ZephyrTest setup and bench guide](ZephyrTest/README.md). It includes M7 firmware, guarded USB-C flashing, display and GC2145 tests, GPT/FAT32/exFAT storage checks, and dual-stack HTTP, CoAP and mDNS diagnostics. The instructions below apply to the original Arduino sketch.

## Hardware

| Component | Project settings |
| --- | --- |
| [Arduino GIGA R1 WiFi](https://docs.arduino.cc/hardware/giga-r1-wifi/) | STM32H747XI, M7 at 480 MHz and M4 at 240 MHz, 8 MB external SDRAM. Use the main M7 core. Connect the Wi-Fi antenna. USB-C handles programming and Serial. USB-A hosts the drive. |
| [GIGA Display Shield](https://docs.arduino.cc/hardware/giga-display-shield/) | 800 × 480 landscape RGB touchscreen. The sketch draws a native-size preview and polls touch input. |
| [Arducam GC2145](https://docs.arduino.cc/tutorials/giga-r1-wifi/giga-camera/) | 2 MP colour DVP module for GIGA R1 WiFi. The sketch uses QVGA (320 × 240) to keep a frame within 153,600 bytes and limits preview updates to 10 per second. |

The order manifest identifies the camera as GC2145. The UC-A67 PCB marking alone is ambiguous. When upgrading from the monochrome sketch, replace the entire GigaCamera sketch folder including Colour.h and config.h. Keep your local arduino_secrets.h. No sensor selection is required.

With power disconnected, fit the shield and attach the camera to its camera header following the [connector orientation guide](https://docs.arduino.cc/tutorials/giga-display-shield/camera-tutorial/). Use a FAT32 flash drive in the [USB-A host port](https://docs.arduino.cc/tutorials/giga-r1-wifi/giga-usb/).

## Build and upload

Open [GigaCamera.ino](GigaCamera/GigaCamera.ino) in Arduino IDE 2. Select Arduino Giga R1, Main Core, and the default flash split. Install the board package and libraries below in Boards Manager and Library Manager or use Arduino CLI from the repository root.

```sh
arduino-cli core update-index
arduino-cli core install arduino:mbed_giga@4.6.0
arduino-cli lib update-index
arduino-cli lib install "Adafruit BusIO@1.17.4" "Adafruit GFX Library@2.0.1" "Arduino_GigaDisplay_GFX@1.2.0" "Arduino_GigaDisplayTouch@1.1.2" "Arduino_USBHostMbed5@0.3.1" "arducam_dvp@1.0.0"
arduino-cli compile --fqbn arduino:mbed_giga:giga GigaCamera
arduino-cli board list
arduino-cli upload --fqbn arduino:mbed_giga:giga --port PORT GigaCamera
```

Replace PORT with the USB-C serial port shown by the board list. The core provides WiFi and Mbed FAT support. Use the Arducam DVP driver for this sketch.

For Wi-Fi, keep your local `GigaCamera/arduino_secrets.h` or create it with these two definitions, substituting your own values before compiling.

```cpp
#define SECRET_SSID "your-network"
#define SECRET_PASS "your-password"
```

Git ignores this header. Without it, preview and snapshots work offline. A normal-priority Mbed thread attempts to join once before display, touch, camera and USB-A initialization. With credentials, the display can remain blank for up to 12 seconds during this test. Startup proceeds immediately on a completed attempt, including failure. After 12 seconds the sketch starts the peripherals even if the radio is busy. The same worker continues and checks the connection every five seconds. Without credentials there is no startup wait. The sketch opens no network services.

## Wi-Fi diagnostics

Open Serial Monitor at 115200 baud. Send lowercase `n` for a current report, including whether the secrets header was found and whether each credential is set. Neither credential value is printed. These checks cannot verify that the values are correct.

The Serial line beginning with `Before peripherals` records the first attempt before the display, touch controller, GC2145 and USB host start. Send `n` to replay it alongside the current state. If it says connected, check that the link survives peripheral startup. If it says scan pending, the scan was already waiting before those initialization calls. The worker context and linked libraries still differ from MeshProbe. The startup window does not cancel a pending driver call.

- **Wi-Fi disabled** means the header was missing or the SSID was empty. Check the filename and location, then rebuild and upload.
- **scan** runs the same 64-entry station scan as [MeshProbe](MeshProbe/README.md) before each explicit WPA2 join. Serial reports scan time, result count, number of matching entries and strongest matching signal. A negative result indicates a scan error. The sketch still tries to join if the scan fails or misses a hidden network.
- **direct begin** calls `WiFi.begin` with explicit `ENC_TYPE_WPA2` after the scan. This is the default for password-protected networks. The driver chooses the access point by SSID. The signal summary does not identify the node actually selected. The core maps the explicit parameter to WPA/WPA2. For other security modes set `directWpa2` to false in config.h and rebuild.
- **auto begin** uses the core's automatic network scan and security selection. This path is also used for empty passwords.
- **localIP** and **RSSI** identify address and signal readings after the driver reports a connection. Send `n` to see the last join result and any available IP.
- Each pending step has its own timer. The driver receives a 10-second connect timeout. It cannot interrupt every blocking call. After 15 seconds **pending** flags that the named call has not returned. If the timer continues to advance, the main loop is still servicing diagnostics. If it freezes, try `n` and note whether the camera preview still moves.
- **Join failed** includes the numeric driver result and elapsed time in Serial. In automatic mode a failed scan or connection can produce the same status. Check network visibility, antenna and credentials. Send `w` to retry once the attempt finishes. The sketch ignores retries during an active join or while connected.
- **Connected** shows the assigned IP address and signal strength in dBm. Serial distinguishes the result of the last join from the current link status.
- **Wi-Fi thread start failed** means Mbed could not start the worker. The camera loop continues offline.

To test offline operation with credentials present, boot with the access point unavailable. Check the moving preview, save a snapshot and send `n` while Wi-Fi is joining. Restore the access point and send `w` after the failed attempt.

## Hardware checks

1. Boot without a drive. Confirm the sensor name and moving preview. If initialization fails or frames time out, use the diagnostics below.
2. Insert a FAT32 drive. Tap the display twice, releasing between taps. Wait for **Saved** after each tap. The sketch mounts for each save, creates a numbered file exclusively, closes it and unmounts before reporting success. Keep the drive connected during writes.
3. Check the drive on a computer. Each IMG00001.BMP-style file should open in colour at 320 × 240 and occupy 153,666 bytes including the 66-byte header. Restart with the same drive and confirm that earlier images remain intact.
4. With Wi-Fi configured, check the displayed IP against the router's client list. Serial Monitor at 115200 baud accepts lowercase `w` to retry Wi-Fi and `s` to save a frame without touch.


## Camera diagnostics

Open Serial Monitor at 115200 baud and send lowercase `i`. The first line checks I²C communication, followed by the startup result and the latest frame status.

- **0x3C no response** — Power down and check the module orientation, pin alignment and shield seating before retrying.
- **0x3C ACK** — A device answered at the GC2145 address. This alone does not confirm its identity or video output.
- **GC2145 initialization failed** — Reset with Serial Monitor open to check the driver messages. Verify the Arducam DVP library version and the sensor listed on the order.
- **No current frame** after successful initialization — Check the camera connector for incomplete contact on the clock and data pins. If available, test with the camera directly on the GIGA header after powering down and removing the shield for an isolated camera test using the Arducam CameraCaptureRawBytes example configured for GC2145.
- **Distorted colours** — Send lowercase `b` to toggle RGB565 byte order for preview and snapshots. If that fixes the colours, set `reverseCameraBytes` to true in config.h and rebuild.

The host test in tests/bitmap.cpp generates two identical BMPs from opposite input byte orders and simulates a failed write. Run it in a temporary directory with a C++14 compiler. Expected quadrants are red and green above blue and white.
