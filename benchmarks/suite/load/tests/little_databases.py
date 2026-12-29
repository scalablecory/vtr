"""A stand-in for the shop's two databases, for the tests of the load tool: ../../database.py finds
it as it finds the real ones, asks it, and gets the numbers that the test's server keeps.

It is a folder for VTR_BENCH. In place of psql is a script here that asks the test's server over a
socket, and the same socket speaks as much of memcached as is needed. No program of the real folder
runs.
"""
import json
import os
import socketserver
import struct
import sys

PSQL = """#!%s
import socket, sys
sys.stdin.read()
with socket.create_connection(('127.0.0.1', int(sys.argv[sys.argv.index('-p') + 1]))) as line:
    line.sendall(b'counts\\r\\n')
    print(line.makefile().read(), end='')
"""


class Answers(socketserver.StreamRequestHandler):
    def handle(self):
        counts = self.server.count()
        word = self.rfile.readline().strip()
        if word == b'stats':
            self.wfile.write(b'STAT version 1.6.24\r\nSTAT cmd_get %d\r\nSTAT cmd_set %d\r\n'
                             b'STAT pid 1\r\nEND\r\n'
                             % (counts['asked'], counts['stored']))
        elif word == b'counts':
            its = {'new_orders': counts['orders'] - 200_000, 'bytes': 40_000_000,
                   'log_bytes': 3_000_000, 'postgres': '16.4 (Little)',
                   'began': '2027-01-05T10:20:30.000000Z', **counts}
            self.wfile.write(json.dumps({name: value for name, value in its.items()
                                         if name not in ('asked', 'stored')}).encode())


def answering(count):
    """A server on a port of its own, for a thread; count() has the numbers of now, as database.py's
    counts() without the file."""
    server = socketserver.ThreadingTCPServer(('127.0.0.1', 0), Answers)
    server.daemon_threads = True
    server.count = count
    return server


def make(folder, port, following=1, last=200_000):
    """The databases that answer at this port, whose next cold session is `following`."""
    for name in ('usr/lib/postgresql/16/bin/postgres', 'usr/lib/postgresql/16/bin/psql',
                 'usr/bin/memcached'):
        path = os.path.join(folder, 'debs', name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w', encoding='utf-8') as f:
            f.write(PSQL % sys.executable if name.endswith('psql') else '')
        os.chmod(path, 0o700)
    os.makedirs(os.path.join(folder, 'run'), exist_ok=True)
    with open(os.path.join(folder, 'run/ports'), 'w', encoding='utf-8') as f:
        json.dump([port, port], f)
    with open(os.path.join(folder, 'run/cold'), 'wb') as f:
        f.write(struct.pack('=II', following, last))


def next_cold(folder):
    with open(os.path.join(folder, 'run/cold'), 'rb') as f:
        return struct.unpack('=II', f.read())[0]
