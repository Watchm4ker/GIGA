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


def terminal_addresses(records):
    """Keep a link-local scope from zeroconf. Prefer a ULA when available."""
    result = []
    for address in records:
        ip = ipaddress.ip_address(address)
        if (ip.version != 6 or ip.ipv4_mapped or ip.is_multicast or ip.is_unspecified or
                ip.is_loopback or (ip.is_link_local and ip.scope_id in (None, "0"))):
            continue
        result.append(ip)
    if not result:
        raise ValueError("No usable GIGA AAAA record. Supply a ULA or fe80::...%index.")
    return [str(ip) for ip in sorted(result, key=lambda ip: (ip.is_link_local, not ip.is_private))]


def discover(expected=None, hostname="giga-test"):
    from zeroconf import IPVersion, ServiceBrowser, ServiceStateChange, Zeroconf
    from threading import Event
    seen = Event()
    service = "_http._tcp.local."
    instance = hostname + "." + service

    def found(zeroconf, service_type, name, state_change):
        if name.lower() == instance and state_change == ServiceStateChange.Added:
            seen.set()

    options = {}
    terminal = hostname == "giga-terminal"
    if expected and not terminal:
        # Select the same PC interface as the direct IPv4 tests. Connecting
        # a UDP socket selects a route without sending any packets.
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as route:
            route.connect((expected, 5353))
            local = route.getsockname()[0]
        print(f"DNS-SD via local IPv4 {local}", flush=True)
        options["interfaces"] = [local]
    version = IPVersion.V6Only if terminal else IPVersion.V4Only
    with Zeroconf(ip_version=version, **options) as zc:
        browser = ServiceBrowser(zc, service, handlers=[found])
        try:
            if not seen.wait(8):
                raise ValueError("No DNS-SD PTR for " + instance)
            info = zc.get_service_info(service, instance, timeout=6000)
            if not info or info.port != 80 or (info.server or "").lower() != hostname + ".local.":
                raise ValueError("Missing DNS-SD address or invalid SRV record")
            addresses = (terminal_addresses(info.parsed_scoped_addresses(IPVersion.V6Only))
                         if terminal else info.parsed_addresses())
            if not addresses or (expected and expected not in addresses):
                raise ValueError(f"DNS-SD advertised a different board address {addresses}")
            print(f"DNS-SD PASS {info.server}:{info.port} {addresses}")
            return expected or addresses[0]
        finally:
            browser.cancel()


def diagnose(host, hostname="giga-test", discovered=False):
    """Run all three checks even if a previous service timed out."""
    failed = []
    checks = [("HTTP TCP/80", http), ("CoAP UDP/5683", coap)]
    if not discovered:
        checks.append(("DNS-SD", discover))
    for label, method in checks:
        try:
            result = method(host, hostname) if label == "DNS-SD" else method(host)
        except (OSError, ValueError, client.HTTPException, ImportError) as exc:
            print(f"{label} FAIL {exc}", flush=True)
            failed.append(label)
        else:
            if label != "DNS-SD":
                print(f"{label} PASS {result}", flush=True)
    if failed:
        raise SystemExit("Failed checks — " + ", ".join(failed))
    print("PASS HTTP, CoAP and DNS-SD")


def exercise(host, rounds, *, verbose=True):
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
            if verbose:
                print(f"{i + 1} {label.upper()} {report}", flush=True)
        if i + 1 < rounds:
            time.sleep(0.7)
    print(f"PASS {host} responded to {rounds} HTTP and {rounds} CoAP requests")


def clock_sample(host):
    before = time.perf_counter()
    report = http(host)
    after = time.perf_counter()
    if "tim2_us" not in report or "tim2_rc" not in report:
        raise ValueError("Missing TIM2 readings. Flash the v8.6 camera DMA test and send t.")
    if type(report["tim2_rc"]) is not int or report["tim2_rc"] != 0:
        raise ValueError(f"TIM2 unavailable (rc={report['tim2_rc']}). Send t.")
    if type(report["tim2_us"]) is not int or not 0 <= report["tim2_us"] < 2**32:
        raise ValueError("Invalid TIM2 sample")
    return before, report, after


def clock_interval(label, first, last):
    # Each board sample falls between a PC request and its reply. Bound
    # elapsed time without assuming equal latency in the two directions.
    start, a, received = first
    sent, b, end = last
    low, high = sent - received, end - start
    if low <= 0 or high < low or high >= 2**32 / 1e6:
        raise ValueError("Invalid interval or PC suspended during clock test")
    if b["http"] <= a["http"] or b["uptime_ms"] < a["uptime_ms"]:
        raise ValueError("Counters restarted or uptime wrapped. Repeat the test.")
    pc = (low + high) / 2
    uncertainty = (high - low) / 2
    kernel = (b["uptime_ms"] - a["uptime_ms"]) / 1000
    # A 32-bit 1 MHz counter rolls over every 71.6 minutes.
    timer = ((b["tim2_us"] - a["tim2_us"]) % 2**32) / 1e6
    frames = b["frames"] - a["frames"]
    print(f"{label} PC={pc:.3f}s +/-{uncertainty:.3f}s "
          f"kernel={kernel:.3f}s ({kernel/pc:.3f}x) TIM2={timer:.3f}s ({timer/pc:.3f}x) "
          f"frames={frames} fps={frames/pc:.2f}", flush=True)
    # Screen for large discrepancies. This is not oscillator calibration.
    if uncertainty > pc * 0.05:
        return f"{label} inconclusive (wide request timing bounds)"
    bad = [name for name, duration in (("kernel", kernel), ("TIM2", timer))
           if not low * 0.98 - 0.002 <= duration <= high * 1.02 + 0.002]
    if bad:
        return f"{label} {', '.join(bad)} outside PC bounds with 2% allowance"
    if frames <= 0:
        return f"{label} inconclusive (no preview progress, send i and t)"
    return None


def check_clocks(host, rounds):
    first = clock_sample(host)
    print("Quiet for 10 seconds. Leave the preview running.", flush=True)
    time.sleep(10)
    middle = clock_sample(host)
    quiet = clock_interval("Quiet", first, middle)
    print(f"Running {rounds} HTTP and CoAP pairs...", flush=True)
    exercise(host, rounds, verbose=False)
    last = clock_sample(host)
    loaded = clock_interval("Loaded", middle, last)
    failures = [reason for reason in (quiet, loaded) if reason]
    if failures:
        raise ValueError("Clock check - " + " / ".join(failures))
    print("PASS Both clocks tracked the PC and the preview advanced in both intervals")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--terminal", action="store_true", help="Use giga-terminal.local for DNS-SD")
    parser.add_argument("host", nargs="?", help="IPv4, hostname or unbracketed fe80::...%%index")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--discover", action="store_true", help="Verify DNS-SD before probing")
    mode.add_argument("--diagnose", action="store_true",
                      help="Test HTTP, CoAP and DNS-SD with bench IPv4 or terminal mDNS/IPv6")
    mode.add_argument("--clock", action="store_true",
                      help="Compare PC time, Zephyr uptime and TIM2 with the camera preview running")
    parser.add_argument("--rounds", type=int)
    args = parser.parse_args()
    hostname = "giga-terminal" if args.terminal else "giga-test"
    if args.diagnose and args.rounds is not None:
        parser.error("--diagnose runs each check once. Omit --rounds.")
    if args.diagnose and not args.terminal:
        try:
            host = str(ipaddress.IPv4Address(args.host or ""))
        except ValueError:
            parser.error("--diagnose requires the board's numeric IPv4 address from n")
        return diagnose(host, hostname)
    rounds = (20 if args.clock else 5) if args.rounds is None else args.rounds
    if not 1 <= rounds <= 100:
        parser.error("Use 1 to 100 rounds")
    if args.terminal:
        by_name = not args.host or args.host.lower().rstrip(".") == hostname + ".local"
        host = None
        if not by_name:
            try:
                host = terminal_addresses([args.host])[0]
            except ValueError:
                parser.error("Use giga-terminal.local, a unicast IPv6 address or fe80::...%index")
        if by_name or args.discover:
            host = discover(host, hostname)
        if args.diagnose:
            return diagnose(host, hostname, discovered=by_name)
    else:
        discovered = discover(hostname=hostname) if args.discover else None
        host = args.host or discovered or hostname + ".local"
    if not host.isascii() or any(c.isspace() for c in host):
        parser.error("Use an address or hostname without a URL scheme or spaces")
    if host.lower().startswith("fe80:") and "%" not in host:
        parser.error("Include the local interface index, for example fe80::1234%12")
    if args.clock:
        if (not args.terminal and not args.host) or rounds < 5:
            parser.error("--clock requires the board's numeric address and at least 5 rounds")
        try:
            ipaddress.ip_address(host)
        except ValueError:
            parser.error("--clock requires a numeric IPv4 or IPv6 address")
        return check_clocks(host, rounds)
    exercise(host, rounds)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, client.HTTPException) as exc:
        sys.exit(f"FAIL {exc}")
