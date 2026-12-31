"""MicroPython Unix exposes packed sockaddr bytes. Emulate RP2 tuples over ::1."""
import sys
import socket
import node_config as config
from giga_link import Link
from giga_net import Endpoint, MDNS


def sockaddr(port):
    return socket.getaddrinfo("::1", port, socket.AF_INET6, socket.SOCK_DGRAM)[0][-1]


class UnixSocket:
    def __init__(self, family, kind):
        self.udp = socket.socket(family, kind)

    def bind(self, address):
        self.udp.bind(sockaddr(address[1]))

    def settimeout(self, seconds):
        self.udp.settimeout(seconds)

    def sendto(self, packet, address):
        # Route the test's mDNS and CoAP ports through a temporary UDP peer.
        assert address == MDNS or address == ("::1", 5683)
        self.port = address[1]
        self.udp.sendto(packet, sockaddr(int(sys.argv[1])))

    def recvfrom(self, size):
        raw, source = self.udp.recvfrom(size)
        family, addr, port, _, _ = socket.sockaddr(source)
        assert family == socket.AF_INET6 and port == int(sys.argv[1])
        return raw, (socket.inet_ntop(family, addr), self.port)

    def close(self):
        self.udp.close()


class Pool:
    AF_INET6 = socket.AF_INET6
    SOCK_DGRAM = socket.SOCK_DGRAM
    socket = UnixSocket


led = []
endpoint = Endpoint(Pool(), config.HOST)
endpoint.open("::1")
link = Link(config.NODE, config.KEY, endpoint.send, led.append)
assert not link.poll(1, 11000)
assert link.poll(2, 12000)
assert not link.poll(3, 13000)
assert led == [False, True]
endpoint.close()
