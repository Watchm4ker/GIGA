# GIGA mesh connection test

This standalone sketch targets Arduino Mbed OS Giga Boards 4.6.0 on the M7 core. It uses the GIGA's bundled WHD driver. Use it with your own WPA2 Personal network and an 8–63 byte passphrase. It does not test WPA3-only, enterprise or open networks.

1. Copy your local GigaCamera/arduino_secrets.h into MeshProbe/arduino_secrets.h. The repository ignores both files. Keep the SECRET_SSID and SECRET_PASS definitions unchanged.
2. Upload MeshProbe.ino and open Serial Monitor at 115200 baud. The camera application is temporarily replaced. The sketch waits for Serial and lists up to nine matches from up to 64 scan results, strongest first. Only the last three bytes of each BSSID are printed. The security number is the Mbed NSAPI enum.
3. Send one character. Reset the board and reopen Serial Monitor if necessary before each subsequent trial. Rankings may change, so compare BSSID suffixes across resets. If a call hangs, record the last line and reset.

| Input | What is tested |
| --- | --- |
| a | Normal Arduino WiFi.begin with the same explicit WPA2 setting as GigaCamera, followed by an IP check. This runs after a scan on the main thread, without peripherals. |
| u | WHD join by SSID, using WPA2 AES and no IP configuration. Reports the associated node if it matches the list. |
| 1 through 9 | WHD join using the selected node's full BSSID and channel. Uses the same WPA2 AES setting as u. The sketch reads back the actual BSSID to verify the match. |

A zero WHD result means the driver reported a successful wireless join. These radio-only tests do not request a DHCP lease or establish internet access. The Arduino path uses the core's WPA/WPA2 mapping, so differences between a and u can involve security selection as well as IP setup.

If a works, compare the camera application's startup sequence and worker context. If u works but a stalls, check the router's association and DHCP logs. If u stalls and a specific node succeeds, repeat with another node and compare channels, signal levels and security modes. An individual success does not prove that duplicate SSIDs caused the original hang.

Upload GigaCamera again to restore the display, camera and USB application. No router changes or flash formatting are required.
