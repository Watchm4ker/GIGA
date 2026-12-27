# Arduino GIGA R1 WiFi project notes

The owner confirmed on 2026-12-27 that camera capture, Wi-Fi and USB file operations work together on this board. For new projects, start from the [tested GigaCamera implementation](https://github.com/Watchm4ker/GIGA/tree/0daf345c2d140f6ae3c68f8f905997d4cbda307c/GigaCamera) on the usb-exfat branch. Check which storage code is present on your current branch. The original main sketch used Mbed FAT without GPT support.

## Working configuration

- Arduino Mbed OS Giga Boards 4.6.0, main M7 core, GIGA Display Shield. See the [tested dependency versions](https://github.com/Watchm4ker/GIGA/blob/0daf345c2d140f6ae3c68f8f905997d4cbda307c/README.md).
- The owner's UC-A67 is an Arducam GC2145 2 MP colour DVP camera at 0x3C. The PCB marking alone is ambiguous. Use arducam_dvp 1.0.0 with the GigaSensor resolution-return workaround, QVGA RGB565, a 32-byte-aligned 153,600-byte buffer and high byte first. Preserve the byte-order toggle when debugging.
- Start the Wi-Fi worker **before** initializing the display, touch, camera and USB-A host. Let it finish or give it up to 12 seconds, then continue peripheral startup even if the radio is busy. The display can be blank during that window. Starting Wi-Fi after peripherals stalled both scanning and joining. The exact conflict remains unknown.
- The working WPA2 path scans before the explicit join. Multiple BSSIDs sharing an SSID worked without pinning. Keep radio calls in the normal-priority Mbed worker and display calls on the main thread. The driver timeout alone did not bound every call. Keep arduino_secrets.h local and ignored. Never log credentials.
- Enable USB-A power with PA_15 HIGH. USB detection only confirms enumeration. The owner's FAT32 drive uses GPT with 512-byte sectors. A protective MBR entry of 0xEE calls for GPT parsing. Reuse UsbStorage.h with Arduino_USBHostMbed5 0.3.1 and SdFat - Adafruit Fork 2.3.103. Preserve the last-LBA capacity correction for that host version and recheck it when upgrading. The bundled core disables exFAT.
- Preserve GPT checksum, bounds and single-data-partition checks. Leave EFI and reserved partitions alone. FAT32 on GPT was verified on hardware. exFAT was tested with disk images. Start with a read-only probe before suggesting any drive changes.

## Bring-up checks

At 115200 baud, use n for the early and current Wi-Fi reports, i for camera status, u for the read-only USB probe and s for a snapshot. Verify the saved BMP on a computer. MeshProbe is the standalone connection test if the integrated application stalls again.
