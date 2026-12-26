"""Runs ethernet_who_has (the command given) in a network of its own, and Linux looks for it and
for a machine that is not there. Then, without a word unless it goes wrong: what must get no
answer."""
import pathlib
import socket
import struct
import subprocess
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

ARP, QUESTION, ANSWER = 0x0806, 1, 2
OURS = bytes.fromhex('020000000020')


def frame(sender, op, asked):
    """An ARP packet of 192.0.2.1 to everybody, made without vtr, as short as Linux makes them."""
    return (b'\xff' * 6 + sender + struct.pack('!HHHBBH', ARP, 1, 0x0800, 6, 4, op) + sender +
            socket.inet_aton('192.0.2.1') + bytes(6) + socket.inet_aton(asked))


def found():
    neighbours = subprocess.run(['ip', 'neigh', 'show', 'dev', 'tap0'], check=True,
                                capture_output=True, text=True).stdout
    return 'REACHABLE' in neighbours


net.enter()
net.add_device('tap0', 'tap', '192.0.2.1/24')
net.start('./ethernet_who_has')
net.show('ip neigh add 192.0.2.20 dev tap0 use')
net.show('ip neigh add 192.0.2.21 dev tap0 use')
net.wait_until(found, 'Linux has found nobody', 5)
net.show('ip neigh show dev tap0 | sort')

wire = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(ARP))
wire.bind(('tap0', ARP))
wire.settimeout(10)
phone, other, group = (bytes.fromhex(card + '0000000007') for card in ('02', '06', '01'))
for sender, op, asked in ((other, QUESTION, '192.0.2.21'), (other, ANSWER, '192.0.2.20'),
                          (group, QUESTION, '192.0.2.20'), (phone, QUESTION, '192.0.2.20')):
    wire.send(frame(sender, op, asked))
while True:  # Linux's questions are seen here too
    seen = wire.recv(2048)
    if seen[6:12] == OURS:
        break
if len(seen) != 60 or seen[:6] != phone:
    sys.exit('ethernet_who_has answers what it must not: ' + seen.hex())
