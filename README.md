# GIGA camera starter

Preview a 320 × 240 monochrome camera feed on the GIGA Display Shield. Tap anywhere to save a frame to a USB drive. The status lines show Wi-Fi, camera and storage activity. Images stay on the device and USB drive.

## Hardware and sensor selection

| Component | Project settings |
| --- | --- |
| [Arduino GIGA R1 WiFi](https://docs.arduino.cc/hardware/giga-r1-wifi/) | STM32H747XI, M7 at 480 MHz and M4 at 240 MHz, 8 MB external SDRAM. Use the main M7 core. Connect the Wi-Fi antenna. USB-C handles programming and Serial. USB-A hosts the drive. |
| [GIGA Display Shield](https://docs.arduino.cc/hardware/giga-display-shield/) | 800 × 480 landscape RGB touchscreen. The sketch draws a native-size preview and polls touch input. |
| [Arducam HM01B0](https://store.arduino.cc/products/hm01b0-qvga-monochrome-dvp-camera-module-for-arduino-giga-r1-wifi-board) | QVGA monochrome, default setting. The driver packs 153,600 DMA bytes into 76,800 grayscale bytes. |
| [Arducam HM0360](https://store.arduino.cc/products/hm0360-vga-monochrome-dvp-camera-module-for-arduino-giga-r1-wifi-board) | VGA monochrome, operated at QVGA. Set USE_HM0360 to 1 in [config.h](GigaCamera/config.h). |

Arduino shows the UC-A67 Rev.A marking on both camera listings. Check the module label or order details for the sensor. Both drivers use I²C address 0x24. The sketch requests 30 fps from the sensor and limits preview updates to 10 per second.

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

For Wi-Fi, copy [arduino_secrets.h.example](GigaCamera/arduino_secrets.h.example) to `GigaCamera/arduino_secrets.h`, enter the network name and password locally, then rebuild and upload. Git ignores this header. Without it, preview and snapshots work offline. The sketch attempts to join once at startup. Connecting can pause the preview. It displays the assigned IP and opens no network services.

## Hardware checks

1. Boot without a drive. Confirm the sensor name and moving preview. If initialization fails or frames time out, check the sensor selection and header orientation with power off.
2. Insert a FAT32 drive. Tap the display twice, releasing between taps. Wait for **Saved** after each tap. The sketch mounts for each save, creates a numbered file exclusively, closes it and unmounts before reporting success. Keep the drive connected during writes.
3. Check the drive on a computer. Each binary PGM file should contain a 15-byte header and 76,800 grayscale samples. Restart with the same drive and confirm that earlier images remain intact.
4. With Wi-Fi configured, check the displayed IP against the router's client list. Serial Monitor at 115200 baud accepts lowercase `w` to retry Wi-Fi and `s` to save a frame without touch.
