"""Raspberry Pi Pico W / MicroPython. Copy this file last."""
from machine import Pin
import network
import socket
import time
import node_config as config
from giga_link import run

if config.NODE != 2:
    raise ValueError("Install the PicoW configuration")

led = Pin("LED", Pin.OUT)
wifi = network.WLAN(network.WLAN.IF_STA if hasattr(network.WLAN, "IF_STA") else network.STA_IF)
peer = (config.HOST, 5683)
udp = None
previous = time.ticks_ms()
elapsed = 0


def seconds():
    global previous, elapsed
    now = time.ticks_ms()
    elapsed += time.ticks_diff(now, previous)
    previous = now
    return elapsed // 1000


def reconnect():
    global udp
    if not wifi.isconnected():
        if udp is not None:
            udp.close()
            udp = None
        wifi.active(True)
        wifi.connect(config.SSID, config.PASSWORD)
        start = time.ticks_ms()
        while not wifi.isconnected():
            if time.ticks_diff(time.ticks_ms(), start) > 12000 or wifi.status() < 0:
                wifi.disconnect()
                raise OSError("Wi-Fi unavailable")
            time.sleep_ms(200)
    if udp is None:
        udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        udp.settimeout(2)


def send(packet):
    udp.sendto(packet, peer)
    data, address = udp.recvfrom(128)
    if address[0] != peer[0] or address[1] != peer[1]:
        raise OSError("Wrong peer")
    return data


print("PicoW / MicroPython")
run(config.NODE, config.KEY, send, led.value, seconds, reconnect)
