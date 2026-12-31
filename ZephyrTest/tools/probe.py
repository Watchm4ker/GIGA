"""Exercise the GIGA over fresh HTTP connections and confirmable CoAP GETs."""
import argparse
import http.client as client
import ipaddress
import json
import secrets
import socket
import sys
import time


def validate(body):
    report = json.loads(body)
    keys = ("uptime_ms", "frames", "touches", "mounted", "saved", "http", "coap")
    if (not isinstance(report, dict) or report.get("board") != "GIGA-R1"
            or not all(type(report.get(k)) is int for k in keys)):
        raise ValueError("Missing GIGA diagnostics")
    return report


def http(host, port=80):
    with socket.create_connection((host, port), timeout=4) as sock:
        # Keep the local Windows interface index out of the HTTP Host header.
        name = "[" + host.split("%")[0] + "]" if ":" in host else host
        sock.sendall(f"GET / HTTP/1.1\r\nHost: {name}\r\nConnection: close\r\n\r\n".encode("ascii"))
        with client.HTTPResponse(sock) as response:
            response.begin()
            if response.status != 200 or not response.length or response.length > 512:
                raise ValueError(f"Unexpected HTTP response {response.status}")
            return validate(response.read())


def coap(host, port=5683):
    # RFC 7252, version 1, CON, TKL=4, GET, Uri-Path number 11 length 6.
    key = secrets.token_bytes(6)
    packet = b"\x44\x01" + key + b"\xb6status"
    family, kind, proto, _, dest = socket.getaddrinfo(host, port, type=socket.SOCK_DGRAM)[0]
    with socket.socket(family, kind, proto) as sock:
        sock.connect(dest)
        sock.settimeout(3)
        sock.send(packet)
        data = sock.recv(512)
    # ACK, 2.05 Content, same message ID and token, Content-Format 50 (JSON).
    if not data.startswith(b"\x64\x45" + key + b"\xc1\x32\xff"):
        raise ValueError("Wrong CoAP ACK, token or content format")
    return validate(data[11:])


def discover(expected=None):
    from zeroconf import IPVersion, ServiceBrowser, ServiceStateChange, Zeroconf
    from threading import Event
    seen = Event()
    service = "_http._tcp.local."
    instance = "giga-test." + service

    def found(zeroconf, service_type, name, state_change):
        if name.lower() == instance and state_change == ServiceStateChange.Added:
            seen.set()

    options = {}
    if expected:
        # Select the same PC interface as the direct IPv4 tests. Connecting
        # a UDP socket selects a route without sending any packets.
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as route:
            route.connect((expected, 5353))
            local = route.getsockname()[0]
        print(f"DNS-SD via local IPv4 {local}", flush=True)
        options["interfaces"] = [local]
    with Zeroconf(ip_version=IPVersion.V4Only, **options) as zc:
        browser = ServiceBrowser(zc, service, handlers=[found])
        try:
            if not seen.wait(8):
                raise ValueError("No DNS-SD PTR for " + instance)
            info = zc.get_service_info(service, instance, timeout=6000)
            if (not info or info.port != 80 or (info.server or "").lower() != "giga-test.local."
                    or not info.parsed_addresses()):
                raise ValueError("Missing DNS-SD address or invalid SRV record")
            if expected and expected not in info.parsed_addresses():
                raise ValueError(f"DNS-SD advertised a different board address {info.parsed_addresses()}")
            print(f"DNS-SD PASS {info.server}:{info.port} {info.parsed_addresses()}")
            return expected or info.parsed_addresses()[0]
        finally:
            browser.cancel()


def diagnose(host):
    """Run all three checks even if a previous service timed out."""
    failed = []
    for label, method in (("HTTP TCP/80", http), ("CoAP UDP/5683", coap), ("DNS-SD", discover)):
        try:
            result = method(host)
        except (OSError, ValueError, client.HTTPException, ImportError) as exc:
            print(f"{label} FAIL {exc}", flush=True)
            failed.append(label)
        else:
            if label != "DNS-SD":
                print(f"{label} PASS {result}", flush=True)
    if failed:
        raise SystemExit("Failed checks — " + ", ".join(failed))
    print("PASS HTTP, CoAP and DNS-SD")


def exercise(host, rounds):
    previous = None
    for i in range(rounds):
        for label, method in (("http", http), ("coap", coap)):
            try:
                report = method(host)
            except (OSError, ValueError, client.HTTPException) as exc:
                raise ValueError(f"Round {i + 1} {label.upper()} on {host} failed ({exc})") from exc
            if previous and report["uptime_ms"] < previous["uptime_ms"]:
                raise ValueError("Board uptime decreased during probe")
            if previous and report[previous_method] <= previous[previous_method]:
                raise ValueError(f"{previous_method} request counter did not advance")
            previous, previous_method = report, label
            print(f"{i + 1} {label.upper()} {report}", flush=True)
        if i + 1 < rounds:
            time.sleep(0.7)
    print(f"PASS {host} responded to {rounds} HTTP and {rounds} CoAP requests")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", nargs="?", help="IPv4, hostname or unbracketed fe80::...%%index")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--discover", action="store_true", help="Verify DNS-SD over IPv4 first")
    mode.add_argument("--diagnose", action="store_true",
                      help="Test HTTP, CoAP and DNS-SD independently using the board's IPv4 address")
    parser.add_argument("--rounds", type=int)
    args = parser.parse_args()
    if args.diagnose:
        if args.rounds is not None:
            parser.error("--diagnose runs each check once. Omit --rounds.")
        try:
            host = str(ipaddress.IPv4Address(args.host or ""))
        except ValueError:
            parser.error("--diagnose requires the board's numeric IPv4 address from n")
        return diagnose(host)
    rounds = 5 if args.rounds is None else args.rounds
    if not 1 <= rounds <= 100:
        parser.error("Use 1 to 100 rounds")
    discovered = discover() if args.discover else None
    host = args.host or discovered or "giga-test.local"
    if not host.isascii() or any(c.isspace() for c in host):
        parser.error("Use an address or hostname without a URL scheme or spaces")
    if host.lower().startswith("fe80:") and "%" not in host:
        parser.error("Include the local interface index, for example fe80::1234%12")
    exercise(host, rounds)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, client.HTTPException) as exc:
        sys.exit(f"FAIL {exc}")
