"""Runs printers in a network of its own: this computer, a cable, and a printer at its other end
that answers as printers do, by multicast DNS (RFC 6762, RFC 6763). No packet leaves it."""
import os
import pathlib
import socket
import struct
import subprocess
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path[:0] = [str(ROOT / 'libraries/net/dns/examples'), str(ROOT / 'tools/netns')]
import netns  # noqa: E402
import small_network  # noqa: E402

GROUP = '224.0.0.251'
A, PTR, TXT, SRV = 1, 12, 16, 33
FLUSH = 0x8000  # this is all there is of it


def be_a_printer():
    """At the other end of the cable: answers whoever asks for printers, for good."""
    kind = small_network.wire('_ipp._tcp.local')
    name = b'\x0cHall printer' + kind
    host = small_network.wire('hall.local')

    def record(owner, what, flush, data):
        return owner + struct.pack('>HHIH', what, 1 | flush, 120, len(data)) + data
    says = (struct.pack('>6H', 0, 0x8400, 0, 4, 0, 0) + record(kind, PTR, 0, name) +
            record(name, SRV, FLUSH, struct.pack('>3H', 0, 0, 631) + host) +
            record(name, TXT, FLUSH, b'\x12ty=LaserWriter 400') +
            record(host, A, FLUSH, socket.inet_aton('192.0.2.20')))
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 255)
    me = socket.inet_aton('192.0.2.20')
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, me)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton(GROUP) + me)
    s.bind(('', 5353))
    print('ready', flush=True)
    while True:
        question = s.recv(9000)
        if not question[2] & 0x80 and kind in question:
            s.sendto(says, (GROUP, 5353))


def main():
    netns.reexec_in_netns(mount=True)
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    other_end = subprocess.Popen(['unshare', '-n', sys.executable, '-c',
                                  'print(flush=True); input()'],
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    other_end.stdout.readline()
    there = ['nsenter', '-n', '-t', str(other_end.pid)]
    netns.sh('ip', 'link', 'add', 'home0', 'type', 'veth', 'peer', 'name', 'home1', 'netns',
             str(other_end.pid))
    netns.sh('ip', 'addr', 'add', '192.0.2.7/24', 'dev', 'home0')
    netns.sh('ip', 'link', 'set', 'home0', 'up')
    netns.sh(*there, 'ip', 'addr', 'add', '192.0.2.20/24', 'dev', 'home1')
    netns.sh(*there, 'ip', 'link', 'set', 'home1', 'up')
    # Linux shows a card as a link with a device, and the program looks on cards alone.
    netns.sh('mount', '-t', 'tmpfs', 'none', '/sys/class/net')
    os.makedirs('/sys/class/net/home0/device')
    printer = subprocess.Popen([*there, sys.executable, os.path.abspath(__file__), '--printer'],
                               stdout=subprocess.PIPE)
    try:
        printer.stdout.readline()
        small_network.run()
        small_network.loses()
        printer.kill()
        small_network.run()
        netns.sh('ip', 'link', 'set', 'home0', 'down')
        small_network.run(status=1)
    finally:
        printer.kill()
        other_end.kill()


if sys.argv[1:] == ['--printer']:
    be_a_printer()
else:
    main()
