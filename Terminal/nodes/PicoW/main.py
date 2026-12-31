"""Raspberry Pi Pico W / MicroPython. Copy this file last."""
from machine import Pin
import network
import socket
import time
import node_config as config
from giga_link import run
from giga_net import Endpoint, link_local

if config.NODE != 2:
    raise ValueError("Install the PicoW configuration")

led = Pin("LED", Pin.OUT)
wifi = network.WLAN(network.WLAN.IF_STA if hasattr(network.WLAN, "IF_STA") else network.STA_IF)
endpoint = Endpoint(socket, config.HOST)
previous = time.ticks_ms()
elapsed = 0


def seconds():
    global previous, elapsed
    now = time.ticks_ms()
    elapsed += time.ticks_diff(now, previous)
    previous = now
    return elapsed // 1000


def associated():
    # RP2 reports CYW43_LINK_NOIP (2) while associated without a DHCPv4
    # lease. The link-local address can already be usable in that state.
    return wifi.isconnected() or wifi.status() == 2


def reconnect():
    if not associated():
        endpoint.close()
        wifi.active(True)
        wifi.connect(config.SSID, config.PASSWORD)
        start = time.ticks_ms()
        while not associated():
            if time.ticks_diff(time.ticks_ms(), start) > 12000 or wifi.status() < 0:
                wifi.disconnect()
                raise OSError("Wi-Fi unavailable")
            time.sleep_ms(200)
    # RP2 creates the link-local address and enables SLAAC on its Wi-Fi NIC.
    return link_local(item[0] for item in wifi.ipconfig("addr6"))


print("PicoW / MicroPython")
run(config.NODE, config.KEY, endpoint, led.value, seconds, reconnect)
