#!/usr/bin/env python3
"""The fridge for a home, on a PC of QEMU, in a namespace of the test's own. Its cable goes to a
hub of QEMU's: with QEMU's user network, which gives it an address, and with this program, which
plays the computer that runs the house, frame by frame.

The fridge finds nobody and says so. Then the house's computer says that it is there, and a report
arrives at the place that it named; it says goodbye, and the fridge has no hub again.

usage: fridge_home_qemu_test.py IMAGE [--arch x86_64|aarch64]"""
import argparse
import http.server
import socket
import struct
import sys
import threading
import time

from fridge_qemu_test import SLOWER, Fridge, Lab
from small_network import enter

HOUSE = '10.0.2.2'  # QEMU's name for this machine's loopback
GROUP, PORT = '224.0.0.251', 5353
TYPE, HOST = '_home-assistant._tcp.local', 'house.local'
SAYS = 'The house'
WEB_PORT = 8123


def name(text):
    return b''.join(bytes([len(part)]) + part.encode() for part in text.split('.')) + b'\0'


def record(owner, kind, ttl, data):
    return owner + struct.pack('>HHIH', kind, 1, ttl, len(data)) + data


def announcement(ttl):
    """What the house's computer says of itself; `ttl` 0: goodbye."""
    offered = bytes([len(SAYS)]) + SAYS.encode() + name(TYPE)
    return struct.pack('>6H', 0, 0x8400, 0, 4, 0, 0) + b''.join((
        record(name(TYPE), 12, ttl, offered),
        record(offered, 33, ttl, struct.pack('>3H', 0, 0, WEB_PORT) + name(HOST)),
        record(offered, 16, ttl, b'\x0fversion=2026.12'),
        record(name(HOST), 1, ttl, socket.inet_aton(HOUSE))))


def checksum(data):
    total = sum(struct.unpack('>%dH' % (len(data) // 2), data))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return ~total & 0xffff


def frame(message):
    """As one multicast frame from the house's computer. No UDP checksum (RFC 768)."""
    udp = struct.pack('>4H', PORT, PORT, 8 + len(message), 0) + message
    head = struct.pack('>BBHHHBBH4s4s', 0x45, 0, 20 + len(udp), 1, 0, 255, 17, 0,
                       socket.inet_aton(HOUSE), socket.inet_aton(GROUP))
    head = head[:10] + struct.pack('>H', checksum(head)) + head[12:]
    return bytes.fromhex('01005e0000fb' '020000000077' '0800') + head + udp


def main():
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument('image')
    options.add_argument('--arch', default='x86_64', choices=SLOWER)
    options = options.parse_args()
    enter({})
    web = http.server.ThreadingHTTPServer(('127.0.0.1', WEB_PORT), Lab)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    cable = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    cable.bind(('127.0.0.1', 9001))
    fridge = Fridge(options.image, options.arch, network=[
        '-netdev', 'hubport,id=n0,hubid=0',
        '-netdev', 'user,id=u0', '-netdev', 'hubport,id=h1,hubid=0,netdev=u0',
        '-netdev', 'socket,id=s0,udp=127.0.0.1:9001,localaddr=127.0.0.1:9000',
        '-netdev', 'hubport,id=h2,hubid=0,netdev=s0'])
    slower = SLOWER[options.arch]
    try:
        fridge.within(40 * slower, 'the display: no hub',
                      lambda: 'no hub in this house' in fridge.display())
        # Said until it is heard, as the fridge may not have its address yet.
        end = time.monotonic() + 40 * slower
        while not Lab.reports and time.monotonic() < end:
            cable.sendto(frame(announcement(120)), ('127.0.0.1', 9000))
            time.sleep(1)
        assert Lab.reports, 'no report arrived'
        host, path, body = Lab.reports[0]
        assert (host, path) == ('%s:%d' % (HOUSE, WEB_PORT), '/api/webhook/fridge-3'), (host, path)
        assert body == '4.0', body
        fridge.within(10 * slower, 'the display: its name', lambda: SAYS in fridge.display())
        seen = len(fridge.display())
        cable.sendto(frame(announcement(0)), ('127.0.0.1', 9000))
        fridge.within(10 * slower, 'the display: no hub again',
                      lambda: 'no hub in this house' in fridge.display()[seen:])
    except AssertionError as wrong:
        print('FAIL:', wrong)
        return 1
    finally:
        fridge.proc.kill()
        fridge.proc.wait()
        print(fridge.display())
    print('%d reports' % len(Lab.reports))
    return 0


if __name__ == '__main__':
    sys.exit(main())
