# MARS operator terminal (MCP)

Use the GIGA R1 M7 and Display Shield with the
[Interstate-75w simulator](https://github.com/Watchm4ker/Interstate-75w/tree/mars-mcp).
The MARS build retains the two existing diagnostic nodes. It leaves the camera
and its clock offline, omits the camera DMA, queue and preview buffers, and
uses the former preview area for MARS. The bench and unpaired terminal
profiles keep their original camera operation.

## Pair and build

1. On Interstate-75w, install the matching MARS apps and enable MARS_WIFI.
   Keep the existing private MARS_KEY. Reserve the simulator IPv4 address
   in DHCP if possible. Permit TCP 9475 between the boards on a trusted LAN.
2. Follow the [terminal prerequisites](README.md) through provisioning.
   Stay on the mars-mcp branch in both repositories. The two standard
   node keys and local Wi-Fi header are still required even if those nodes
   are offline.
3. From the Zephyr workspace run the following with the configured Python.
   Enter the simulator IPv4 address and 64 hexadecimal key digits at the
   prompts. Keep the ignored private directory and built firmware private.
   Messages are authenticated but readable on the LAN.

```powershell
& $python .\GIGA\Terminal\pair_mars.py
& $python .\GIGA\ZephyrTest\tools\board.py clean-build --terminal
& $python .\GIGA\ZephyrTest\tools\board.py check --terminal
```

The presence of Terminal/private/mars_config.h at CMake configuration
selects MCP. Always clean-build when adding or removing this file.
Follow the [terminal installation guide](README.md#2-install-the-terminal)
to flash the verified image. Check for the MARS buttons and the absence of
a preview. Never flash a build containing placeholder credentials.

## Bench checklist

- Attach the Wi-Fi antenna, insert the USB-A drive and tap **Probe**.
  Wait for mounted status. A successful probe enables automatic writes.
  Keep the drive connected while logging. No formatting is required.
- **Status** (serial m) polls immediately. The worker polls every ten
  seconds after each transaction. C is cycles, W is survivors, F is free
  heap bytes, D is dynamic payload bytes and K is memory eliminations.
  Compare F with the simulator's 16 KiB reserve and watch for increases in K.
- Tap **Pause** (a), check that C stops across polls, then **Resume** (g)
  and check that C advances. A new round resets the counters. If a reply
  is lost, check status before repeating a command. The simulator retains
  pause until resumed or restarted.
- Tap **Save log** (l) for short tests. Every 20 samples including commands
  and failed polls, the worker requests a verified USB save if ready.
  Each GIGA000.LOG through GIGA999.LOG is a new snapshot of the last 64
  shared events, with GIGA uptime in seconds. Consecutive logs overlap.
  This is sampled telemetry. Short rounds and events during prolonged USB
  outages can be missed. Existing files are never overwritten.
- Confirm the saved counter advances. After a verified save, power down
  between writes before removing the drive. Inspect the log for the
  status, pause and resume records. If saving fails, check the drive and
  available filenames before probing again.

## Build comparison

Zephyr 4.5.1, SDK 1.0.1, M7 and test credentials. Both builds passed the
board tool's vector, partition and ELF/BIN checks.

| Linker region | Terminal a09d0b1 | MCP | Capacity |
| --- | ---: | ---: | ---: |
| Flash | 751,484 B | 751,408 B | 786,432 B |
| Internal RAM | 410,997 B | 261,877 B | 524,288 B |
| SDRAM1 | 1,200 KiB | 758 KiB | 8 MiB |

These figures exclude runtime stack peaks. The Linux host suite exercised
the signed C client with the simulator over loopback. Wi-Fi, touch response
and drive writes still need the physical bench checklist above.
