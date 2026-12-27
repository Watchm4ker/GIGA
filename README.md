# GIGA camera starter

Preview a 320 × 240 RGB565 colour camera feed on the GIGA Display Shield. Tap anywhere to save a frame to a USB drive. The status lines show Wi-Fi, camera and storage activity. Images stay on the device and USB drive.

## Hardware

| Component | Project settings |
| --- | --- |
| [Arduino GIGA R1 WiFi](https://docs.arduino.cc/hardware/giga-r1-wifi/) | STM32H747XI, M7 at 480 MHz and M4 at 240 MHz, 8 MB external SDRAM. Use the main M7 core. Connect the Wi-Fi antenna. USB-C handles programming and Serial. USB-A hosts the drive. |
| [GIGA Display Shield](https://docs.arduino.cc/hardware/giga-display-shield/) | 800 × 480 landscape RGB touchscreen. The sketch draws a native-size preview and polls touch input. |
| [Arducam GC2145](https://docs.arduino.cc/tutorials/giga-r1-wifi/giga-camera/) | 2 MP colour DVP module for GIGA R1 WiFi. The sketch uses QVGA (320 × 240) to keep a frame within 153,600 bytes and limits preview updates to 10 per second. |

The order manifest identifies the camera as GC2145. The UC-A67 PCB marking alone is ambiguous. When upgrading from the monochrome sketch, replace the entire GigaCamera sketch folder including Colour.h and config.h. Keep your local arduino_secrets.h. No sensor selection is required.

With power disconnected, fit the shield and attach the camera to its camera header following the [connector orientation guide](https://docs.arduino.cc/tutorials/giga-display-shield/camera-tutorial/). Use a FAT32 or exFAT flash drive in the [USB-A host port](https://docs.arduino.cc/tutorials/giga-r1-wifi/giga-usb/).

## Build and upload

Open [GigaCamera.ino](GigaCamera/GigaCamera.ino) in Arduino IDE 2. Select Arduino Giga R1, Main Core, and the default flash split. Install the board package and libraries below in Boards Manager and Library Manager or use Arduino CLI from the repository root.

```sh
arduino-cli core update-index
arduino-cli core install arduino:mbed_giga@4.6.0
arduino-cli lib update-index
arduino-cli lib install "Adafruit BusIO@1.17.4" "Adafruit GFX Library@2.0.1" "Arduino_GigaDisplay_GFX@1.2.0" "Arduino_GigaDisplayTouch@1.1.2" "Arduino_USBHostMbed5@0.3.1" "arducam_dvp@1.0.0" "SdFat - Adafruit Fork@2.3.103"
arduino-cli compile --fqbn arduino:mbed_giga:giga GigaCamera
arduino-cli board list
arduino-cli upload --fqbn arduino:mbed_giga:giga --port PORT GigaCamera
```

Replace PORT with the USB-C serial port shown by the board list. Install **SdFat - Adafruit Fork 2.3.103** for its generic block-device interface. Keep Arduino_USBHostMbed5 at 0.3.1 because the adapter accounts for how this release reports capacity. Use the Arducam DVP driver for this sketch.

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

## USB storage

The GIGA 4.6.0 core disables exFAT in its bundled FatFs build. [UsbStorage.h](GigaCamera/UsbStorage.h) passes USB host sector reads and writes to SdFat's FsVolume instead. No SD card, core edits or formatting are needed. For this branch update both GigaCamera.ino and UsbStorage.h and keep your existing local secrets header.

Use a drive with 512-byte logical sectors. The adapter supports a volume starting at sector zero, a primary MBR data partition, or a GPT disk with one Microsoft Basic Data partition containing a supported FAT or exFAT volume. Extended partitions, NTFS, multiple recognized data partitions and 4 KiB logical sectors are outside this test build. The USB host uses 32-bit sector addresses.

A protective MBR entry (0xEE) triggers GPT detection. The adapter validates the primary and backup GPT headers, entry-array checksums and partition bounds before selecting a volume. It skips EFI System and Microsoft Reserved partitions, even if they contain FAT. The selected data partition must not overlap another partition or have required, read-only, hidden, shadow-copy or no-drive-letter attributes. This version supports GPT 1.0 with up to 1024 entries of 128 bytes. It rejects hybrid MBRs and does not repair damaged tables.

On the previous usb-exfat build, only **UsbStorage.h** needs replacing. Use `u` before saving. Look for **GPT protective MBR**, **GPT Basic Data slot**, **Volume starts at LBA** and **USB ready (FAT32)** or **USB ready (exFAT)**. The partition offset is discovered from the drive.

Send lowercase `u` at 115200 baud without tapping the screen. This command disables filesystem writes during the probe and requires no camera frame. It reads the drive geometry, partition information and filesystem. It does not check all files or test write access.

| Serial result | Meaning |
| --- | --- |
| USB detected | The host recognized a mass storage interface. Media readiness is still unknown. |
| USB init code other than 0 | The drive failed readiness or capacity checks before filesystem parsing. |
| USB read failed at LBA | The USB host could not read that sector. |
| MBR slot / GPT Basic Data slot / Volume starts at LBA | The partition layout and selected start sector. |
| USB ready | The volume mounted. FAT type 32 is FAT32 and 64 is exFAT. |

After a successful probe, use `s` or tap to create a numbered BMP. A failed write can leave a partial file. The sketch never formats a drive. On a FAT32 save it marks the optional free-count hint unknown when a valid FSInfo record exists, so a desktop OS can recalculate it. Use a backed-up test drive for initial hardware validation.

Run `bash tests/run_usb.sh /path/to/SdFat-Adafruit/src` on Linux with g++, Python 3, dosfstools and exfatprogs. The tests create temporary sparse disk images with 128 MiB FAT32 and exFAT volumes on sector-zero, MBR and GPT layouts. The GPT disk has 15,360,000 sectors and includes EFI and reserved entries before the data partition. The tests check read-only probing, partition-bounded writes, sequential saves across remounts, BMP size and signature, and filesystem integrity. Invalid layout tests require rejection without writes. The tests simulate USB transfers.

## Hardware checks

1. Boot without a drive. Confirm the sensor name and moving preview. If initialization fails or frames time out, use the diagnostics below.
2. Insert a FAT32 or exFAT drive. Send `u` first and confirm the reported format. Tap the display twice, releasing between taps. Wait for **Saved** after each tap. The sketch mounts for each save, creates a numbered file exclusively, closes it and unmounts before reporting success. Keep the drive connected during writes.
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
