"""Runs ethernet_ping (the command given) in a network of its own, and Linux pings it. Then, without
a word unless it goes wrong: a ping in a frame for another card gets no answer."""
import pathlib
import socket
import struct
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

IPV4, PING = 0x0800, 8
OURS, PHONE = bytes.fromhex('020000000020'), bytes.fromhex('020000000007')


def checksum(data):
    total = sum(struct.unpack(f'!{len(data) // 2}H', data))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return ~total & 0xffff


def ping(card, number):
    """A frame to `card` with ping `number` from 192.0.2.7, made without vtr."""
    echo = struct.pack('!BBHHH', PING, 0, 0, 7, number)
    echo = echo[:2] + struct.pack('!H', checksum(echo)) + echo[4:]
    head = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 20 + len(echo), 0, 0, 64, socket.IPPROTO_ICMP, 0,
                       socket.inet_aton('192.0.2.7'), socket.inet_aton('192.0.2.20'))
    head = head[:10] + struct.pack('!H', checksum(head)) + head[12:]
    return card + PHONE + struct.pack('!H', IPV4) + head + echo


net.enter('ping')
net.add_device('tap0', 'tap', '192.0.2.1/24')
net.start('./ethernet_ping')
net.show('ping -c 3 -i 0.2 192.0.2.20')

wire = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(IPV4))
wire.bind(('tap0', IPV4))
wire.settimeout(10)
wire.send(ping(bytes.fromhex('020000000021'), 1))
wire.send(ping(OURS, 2))
while True:
    seen = wire.recv(2048)
    if seen[:12] == PHONE + OURS:
        break
if len(seen) != 60 or seen[34] != 0 or seen[40:42] != b'\0\2':
    sys.exit('ethernet_ping answers what it must not: ' + seen.hex())
