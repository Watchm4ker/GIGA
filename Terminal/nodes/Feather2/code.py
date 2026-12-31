"""Adafruit Feather ESP32 V2 / CircuitPython. Copy this file last."""
import board
import digitalio
import socketpool
import time
import wifi
import node_config as config
from giga_link import run
from giga_net import Endpoint, link_local

if config.NODE != 1:
    raise ValueError("Install the Feather2 configuration")

led = digitalio.DigitalInOut(board.LED)
led.switch_to_output(value=False)
endpoint = Endpoint(socketpool.SocketPool(wifi.radio), config.HOST)


def set_led(value):
    led.value = value


def reconnect():
    if not wifi.radio.connected:
        endpoint.close()
        wifi.radio.connect(config.SSID, config.PASSWORD, timeout=12)
    local = link_local(wifi.radio.addresses)
    if not local:
        # On ESP32 this starts link-local address creation after association.
        wifi.radio.start_dhcp(ipv6=True)
        for _ in range(15):
            time.sleep(0.2)
            local = link_local(wifi.radio.addresses)
            if local:
                break
    return local


print("Feather2 / CircuitPython")
run(config.NODE, config.KEY, endpoint, set_led, lambda: int(time.monotonic()), reconnect)
