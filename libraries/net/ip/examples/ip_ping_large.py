"""Runs ip_ping_large (the command given) in a network of its own, and Linux's ping asks it with
more than a packet holds. Then, without a word unless it goes wrong: the largest ping there is, and
one whose pieces come in every order."""
import itertools
import pathlib
import socket
import struct
import subprocess
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

LINUX, US = '192.0.2.1', '192.0.2.2'
MORE, PROTOCOL = 0x2000, 1


def checksum(data):
    total = sum(struct.unpack('!%dH' % (len(data) // 2), data))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return total ^ 0xffff


def echo(kind, number, data):
    message = struct.pack('!BBHHH', kind, 0, 0, 7, number) + data
    return message[:2] + struct.pack('!H', checksum(message)) + message[4:]


def pieces(message, number, size):
    """The message in packets of `size` bytes of data. Linux fills in the header's sum."""
    for at in range(0, len(message), size):
        part = message[at:at + size]
        more = MORE if at + size < len(message) else 0
        yield struct.pack('!BBHHHBBH4s4s', 0x45, 0, 20 + len(part), number, more | at // 8, 64,
                          PROTOCOL, 0, socket.inet_aton(LINUX), socket.inet_aton(US)) + part


def seen(wire):
    """The size and the sender of each packet that crossed the wire since the last call."""
    while True:
        try:
            packet = wire.recv(65535)
        except BlockingIOError:
            return
        yield len(packet), socket.inet_ntoa(packet[12:16])


net.enter('ping')
net.add_device('tun0', 'tun', LINUX + '/24')
net.start('./ip_ping_large')
net.show('ping -c 2 -i 0.2 -s 4000 ' + US)
net.show('ping -c 1 -s 8000 ' + US)

subprocess.run(['ping', '-c', '1', '-W', '5', '-s', '65507', US], check=True,
               stdout=subprocess.DEVNULL)

# Linux puts the answer's pieces together before it gives them to this socket.
answers = socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_ICMP)
answers.settimeout(10)
raw = socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_RAW)
wire = socket.socket(socket.AF_PACKET, socket.SOCK_DGRAM, socket.htons(0x0800))
wire.bind(('tun0', 0x0800))
wire.setblocking(False)
data = bytes(i % 251 for i in range(4000))
orders = list(itertools.permutations(range(3)))
for number, order in enumerate(orders, 1):
    parts = list(pieces(echo(8, number, data), number, 1480))
    for i in order:
        raw.sendto(parts[i], (US, 0))
    got = answers.recv(65535)
    if got[20:] != echo(0, number, data):
        sys.exit('the pieces in the order %s: another answer' % (order,))
    # Linux would also take the answer in one packet, larger than tun0 may carry.
    sizes = [size for size, sender in seen(wire) if sender == US]
    if sizes != [1500, 1500, 1068]:
        sys.exit('the answer came in packets of %s bytes' % sizes)
