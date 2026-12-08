#!/usr/bin/env python3
"""Runs the TCP and UDP echo examples and talks to them with Python's socket module."""
import os
import socket
import subprocess
import sys


def start(binary):
    p = subprocess.Popen([binary], stdout=subprocess.PIPE, text=True)
    line = p.stdout.readline()
    return p, int(line.split()[-1])


def main(bindir):
    tcp, port = start(os.path.join(bindir, 'tcp_echo'))
    try:
        for size in (1, 1000, 300000):
            payload = bytes((i * 7) & 0xff for i in range(size))
            with socket.create_connection(('127.0.0.1', port), timeout=5) as c:
                c.sendall(payload)
                c.shutdown(socket.SHUT_WR)
                got = b''
                while len(got) < size:
                    chunk = c.recv(65536)
                    if not chunk:
                        break
                    got += chunk
            assert got == payload, 'tcp echo mismatch for %d bytes' % size
    finally:
        tcp.kill()
    udp, port = start(os.path.join(bindir, 'udp_echo'))
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.settimeout(5)
        for i in range(20):
            msg = b'datagram %d' % i
            s.sendto(msg, ('127.0.0.1', port))
            data, _ = s.recvfrom(2048)
            assert data == msg
    finally:
        udp.kill()
    print('echo examples: ok')


if __name__ == '__main__':
    main(sys.argv[1])
