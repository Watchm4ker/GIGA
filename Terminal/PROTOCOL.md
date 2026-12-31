# Terminal protocol v1

The GIGA is the CoAP server. Each node initiates a session every two seconds and makes a second poll promptly after a command. The server never opens a connection to the node. This lets nodes move between mesh access points and change IP addresses while retaining their provisioned identities.

The transport uses [CoAP over UDP](https://www.rfc-editor.org/rfc/rfc7252) on IPv6 port 5683. The application defines a small authenticated binary body. This is a private profile for testing. A generic CoAP client can still read `GET /status`. `GET /` over HTTP also returns only board diagnostics. Both read-only endpoints remain dual-stack.

## Discovery

Each node sends a [one-shot mDNS query](https://www.rfc-editor.org/rfc/rfc6762#section-5.1) for `giga-terminal.local. IN AAAA` from an ephemeral port on its Wi-Fi link-local address to `[ff02::fb]:5353`. The [Zephyr responder](https://github.com/zephyrproject-rtos/zephyr/blob/4e66dbffab0d56bca34990519c5d1cdcc98dcf36/subsys/net/lib/dns/mdns_responder.c) sends a unicast response. The client checks the query ID, question, owner, record type, lifetime and source address. It uses the responding address only if that address appears in the AAAA answers. The parser accepts the echoed name or a compression pointer to that name.

Discovery locates a candidate. Authentication still depends on the node key and both nonces. The node retains its peer while exchanges succeed and rediscovers after a failed poll or Wi-Fi address change. A provisioned IPv6 literal bypasses mDNS. The node clients never fall back to an A record. The PC diagnostic browses the HTTP service over IPv6 DNS-SD and selects a usable AAAA address.

## Wire format

All integers are unsigned and big-endian. A node sends a CON POST to `/term` with a four-byte token, a single Uri-Path option and Content-Format 42 (application/octet-stream). The server sends a piggybacked ACK with code 2.04 Changed, echoing the message ID and token. Only this exact option set and encoding are accepted.

| Datagram | Prefix in hex, with variable fields in brackets |
| --- | --- |
| Request | `44 02 [MID:2] [token:4] b4 74 65 72 6d 11 2a ff` |
| Reply | `64 44 [MID:2] [token:4] c1 2a ff` |

After that prefix come version 1 (one byte), kind (one byte), node ID (one byte, 1 for Feather2 or 2 for PicoW), a 16-byte client nonce, the fields below and a 32-byte [HMAC-SHA-256](https://www.rfc-editor.org/rfc/rfc2104). The tag covers the entire encoded datagram preceding the tag, including the CoAP header, options and payload marker. Each node has a separate 32-byte key. The node uses `os.urandom` and the GIGA uses `sys_csrand_get` backed by STM32 entropy. The server uses PSA Crypto. CircuitPython can use its built-in `hmac`. The MicroPython fallback implements the standard inner and outer pads over `hashlib.sha256` for the fixed key length.

| Kind | Sender | Fields between the client nonce and tag |
| --- | --- | --- |
| 1 Hello | Node | None |
| 2 Challenge | GIGA | Fresh 16-byte server nonce |
| 3 Report | Node | Server nonce, uptime seconds (4), free heap bytes (4), LED (1), last command ID (8), optional printable ASCII (0–48) |
| 4 Control | GIGA | Server nonce, command (1), command ID (8) |

Only a valid report against the outstanding nonce pair updates the node's record. Each challenge expires after eight seconds and can be consumed once. A two-second socket timeout permits one retransmission of the identical packet. The server caches the latest authenticated exchange per node until expiry. A duplicate returns the cached reply without repeating a log entry or extending online status. Invalid messages receive no reply.

Command 0 is idle, 1 requests a runtime report, 2 sets the LED on and 3 sets it off. The GIGA assigns an eight-byte command ID on first delivery, using the first eight bytes of the random server challenge with the high bit set. Zero means no previous command. Pending commands retain their ID across fresh polls. A node checks both nonces and the request identifiers before acting. It acknowledges the last applied ID in its next report. The terminal also checks reported LED state on LED confirmations. Commands expire after 15 seconds or when the node goes offline after ten seconds of silence. An unconfirmed command might already have executed.

## Boundaries

Only the local display and USB-C console can request commands. There is no shell, arbitrary pin access, executable upload, remote camera stream or network filesystem. Node reports can contain one short application log string. Call `link.log("message")` before the next `link.poll(...)` when embedding this client. The most recent unsent string replaces any previous one.

HMAC authenticates the exchanges. It provides no confidentiality, forward secrecy or availability guarantee. The client checks command replies only within a live poll. A captured hello can disrupt an outstanding challenge, but cannot register a device or authorize a command. Device compromise, flooding, physical access and key extraction are outside the prototype's scope. Use an isolated test LAN. For deployment beyond that boundary, revisit a standard protected transport such as [OSCORE](https://www.rfc-editor.org/rfc/rfc8613) or DTLS and key lifecycle management.
