# GIGA mDNS probe

This standalone sketch advertises `giga-camera.local` and the DNS-SD instance `GIGA Camera Test._http._tcp.local.` on TCP port 80. The HTTP response contains the hostname, IPv4 address and uptime. It does not serve camera images or files. Run it on a trusted LAN. It uses plain HTTP and requires no login.

## Load the test

1. Connect the GIGA R1 WiFi antenna. Use Arduino Mbed OS Giga Boards **4.6.0**, Arduino Giga R1, Main Core (M7).
2. Install **ArduinoMDNS 1.0.1** from Library Manager. The board core provides WiFi and WiFiUDP.
3. Copy your local `GigaCamera/arduino_secrets.h` into this folder beside `MDNSProbe.ino`. Keep the existing `SECRET_SSID` and `SECRET_PASS` string definitions for WPA2 Personal. Git ignores this file.
4. Upload the sketch. It temporarily replaces the camera application. No shield or USB drive is required. Open Serial Monitor at **115200 baud** and send lowercase `n` to repeat the status and URLs.

The normal-priority Wi-Fi worker scans before joining by SSID, as in MeshProbe. It starts HTTP after the board receives an IPv4 address, then joins the IPv4 mDNS group on UDP 5353. The sketch does not initialize the display, touch, camera or USB host. If the connection drops or the IP changes, reset for a fresh trial. Use a unique host label if another device already uses this name.

## Verify from a second device

1. Open the numeric HTTP URL printed by Serial Monitor. Confirm the page says **GIGA mDNS probe**. This checks TCP and HTTP without using a name.
2. Open **http://giga-camera.local/**. Confirm the same IP is displayed and the uptime increases on reload. On Windows, try `curl.exe --noproxy "*" http://giga-camera.local/` to avoid a browser proxy or HTTPS upgrade.
3. Browse for the service. On macOS or Windows with Bonjour's dns-sd tool installed, run the following commands in separate terminals. Stop with Ctrl+C.

```sh
dns-sd -B _http._tcp local.
dns-sd -L "GIGA Camera Test" _http._tcp local.
```

On Linux with Avahi tools, run `avahi-browse -rt _http._tcp`. Look for **GIGA Camera Test** pointing to **giga-camera.local** on port **80**. A working browser lookup alone does not verify service discovery.

4. Repeat from another mesh node on the same LAN. Compare the serial counters before and after. Multicast filtering, client isolation, separate VLANs and client-side caches can affect these tests.

## Check repeated requests

Alternate between the IP address and the hostname several times without resetting the board. Each successful request should print `HTTP test page sent` followed by `HTTP client closed`. Send lowercase `n` to check that the `HTTP` count keeps rising. Browsers may request extra resources or open idle connections, so you may see extra sends or closes.

On GIGA core 4.6.0, calling `close()` on a socket returned by `accept()` releases it. Explicitly deleting it afterwards can freeze the probe after the first response.

## Interpret the results

- **multicast joined** means the board joined the group. **service registered** means the library accepted the record. Verify reception from the second device.
- **UDP rx/tx** count accepted datagrams and successful socket sends, including announcements and unrelated mDNS traffic. **errors** includes failed sends, receive errors and discarded short or possibly truncated packets. **HTTP** counts completed page sends.
- If the numeric URL works but the name fails, check the client's mDNS support and compare devices on the same mesh node. If the name works but the service is absent, check the DNS-SD browser and the service registration status.
- If the scan or join stalls, the main loop continues printing the current phase. Reset to retry. Upload GigaCamera again to restore normal operation.
