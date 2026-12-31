"""Adafruit Feather ESP32 V2 / CircuitPython. Copy this file last."""
import board
import digitalio
import socketpool
import time
import wifi
import node_config as config
from giga_link import run

if config.NODE != 1:
    raise ValueError("Install the Feather2 configuration")

led = digitalio.DigitalInOut(board.LED)
led.switch_to_output(value=False)
peer = (config.HOST, 5683)
pool = socketpool.SocketPool(wifi.radio)
udp = None
buffer = bytearray(128)


def set_led(value):
    led.value = value


def reconnect():
    global udp
    if not wifi.radio.connected:
        if udp is not None:
            udp.close()
            udp = None
        wifi.radio.connect(config.SSID, config.PASSWORD, timeout=12)
    if udp is None:
        udp = pool.socket(pool.AF_INET, pool.SOCK_DGRAM)
        udp.settimeout(2)


def send(packet):
    udp.sendto(packet, peer)
    size, address = udp.recvfrom_into(buffer)
    if address[0] != peer[0] or address[1] != peer[1]:
        raise OSError("Wrong peer")
    return bytes(buffer[:size])


print("Feather2 / CircuitPython")
run(config.NODE, config.KEY, send, set_led, lambda: int(time.monotonic()), reconnect)
