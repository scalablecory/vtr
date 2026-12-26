"""Runs ip_ping (the command given) in a network of its own, and Linux's ping asks it. Then,
without a word unless it goes wrong: what must get no answer, and the longest ping that fits."""
import pathlib
import socket
import struct
import subprocess
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

LINUX, US, EVERYBODY = '192.0.2.1', '192.0.2.2', '192.0.2.255'
REPLY, REQUEST = 0, 8


def checksum(data):
    total = sum(struct.unpack('!%dH' % (len(data) // 2), data))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return total ^ 0xffff


def packet(source, kind, number):
    """An echo message in a whole packet, made without vtr. Linux fills in the header's sum."""
    message = struct.pack('!BBHHH', kind, 0, 0, 7, number)
    message = message[:2] + struct.pack('!H', checksum(message)) + message[4:]
    return struct.pack('!BBHHHBBH4s4s', 0x45, 0, 28, 0, 0, 64, 1, 0, socket.inet_aton(source),
                       socket.inet_aton(US)) + message


net.enter('ping')
net.add_device('tun0', 'tun', LINUX + '/24')
net.start('./ip_ping')
net.show('ping -c 3 -i 0.2 ' + US)

wire = socket.socket(socket.AF_PACKET, socket.SOCK_DGRAM, socket.htons(0x0800))
wire.bind(('tun0', 0x0800))
wire.settimeout(10)
raw = socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_RAW)
for number, (source, kind) in enumerate([(LINUX, REPLY), (EVERYBODY, REQUEST), (LINUX, REQUEST)]):
    raw.sendto(packet(source, kind, number), (US, 0))
while True:  # the packets that we send are seen here too
    seen = wire.recv(2048)
    if seen[12:16] == socket.inet_aton(US):
        break
if seen[16:] != socket.inet_aton(LINUX) + packet(LINUX, REPLY, 2)[20:]:
    sys.exit('ip_ping answers what it must not: ' + seen.hex())

subprocess.run(['ping', '-c', '1', '-W', '5', '-s', '1472', US], check=True,
               stdout=subprocess.DEVNULL)
