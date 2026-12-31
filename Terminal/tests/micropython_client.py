"""Run with the MicroPython Unix port in a temporary provisioned directory."""
import sys
import socket
import node_config as config
from giga_link import Link

udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
udp.settimeout(2)
peer = socket.getaddrinfo("127.0.0.1", int(sys.argv[1]), socket.AF_INET, socket.SOCK_DGRAM)[0][-1]


def send(raw):
    udp.sendto(raw, peer)
    return udp.recvfrom(128)[0]


led = []
link = Link(config.NODE, config.KEY, send, led.append)
assert not link.poll(1, 11000)
assert link.poll(2, 12000)
assert not link.poll(3, 13000)
assert led == [False, True]
udp.close()
