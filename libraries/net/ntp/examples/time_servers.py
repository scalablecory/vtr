"""Time servers for the examples that use real sockets: this machine alone, in a network of its
own, with three small NTP servers on its loopback. No packet leaves it, nothing outside it
changes, and it needs no rights (an unprivileged user and network namespace).

- 127.0.0.1 is 1.25 s ahead of this machine's clock, at stratum 1;
- 127.0.0.2 refuses every client (a DENY kiss);
- 127.0.0.3 does not know the time (leap indicator 3, stratum 16);
- 127.0.0.4 has no server at all.
"""
import pathlib
import socket
import struct
import subprocess
import sys
import threading
import time

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import netns  # noqa: E402

UNIX_TO_NTP = 2208988800  # seconds from 1900 to 1970 (RFC 5905 6)


def stamp(seconds):
    whole = int(seconds)
    return struct.pack('>II', (whole + UNIX_TO_NTP) & 0xffffffff,
                       int((seconds - whole) * 2**32) & 0xffffffff)


def reply(request, manner):
    """The answer to a client's request (RFC 5905 7.3), in the given manner."""
    version = (request[0] >> 3) & 7
    origin = request[40:48]
    now = time.time() + 1.25
    if manner == 'deny':
        first, stratum, reference = (3 << 6) | (version << 3) | 4, 0, b'DENY'
    elif manner == 'unsynchronized':
        first, stratum, reference = (3 << 6) | (version << 3) | 4, 16, b'INIT'
    else:
        first, stratum, reference = (version << 3) | 4, 1, b'GPS\0'
    header = struct.pack('>BBbbII4s', first, stratum, 6, -20, 0, 1 << 10, reference)
    return header + stamp(now - 16) + origin + stamp(now) + stamp(now)


def _serve(sock, manner):
    while True:
        request, sender = sock.recvfrom(512)
        if len(request) >= 48 and request[0] & 7 == 3:
            sock.sendto(reply(request, manner), sender)


def enter():
    """Starts this script again in a network of its own, and there the three servers."""
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    for address, manner in (('127.0.0.1', 'ahead'), ('127.0.0.2', 'deny'),
                            ('127.0.0.3', 'unsynchronized')):
        server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        server.bind((address, 123))
        threading.Thread(target=_serve, args=(server, manner), daemon=True).start()


def run(*arguments):
    """Runs the example, whose command this script was given, and shows its command line."""
    print('$', pathlib.Path(sys.argv[1]).name, *arguments, flush=True)
    subprocess.run(sys.argv[1:] + list(arguments), check=False, timeout=30)
