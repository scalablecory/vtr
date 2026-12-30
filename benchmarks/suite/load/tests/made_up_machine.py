#!/usr/bin/env python3
"""A shop of Linux that behaves as vtr's shop in a machine of its own does toward the suite: it
reaches no database and takes the connections that wait at its port --parked (Joiner.cs has the
words), or with --cores N at the N from there on, here one set for all cores. So all but the machine
itself can be tried (on_hyperv.Here):

  suite_check.py FOLDER --machine "benchmarks/suite/load/tests/made_up_machine.py SHOP"

It says what the image says: its address when all ports listen, and its end.
"""
import hmac
import os
import queue
import socket
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '../..'))
import database  # noqa: E402

SECONDS = 10


def read(connection, size):
    out = b''
    while len(out) < size and (piece := connection.recv(size - len(out))):
        out += piece
    return out


def carry(one, other):
    try:
        while piece := one.recv(65536):
            other.sendall(piece)
    except OSError:
        pass
    for end in (one, other):
        try:
            end.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass


def go(work, *args):
    threading.Thread(target=work, args=args, daemon=True).start()


class Parked:
    """The connections that wait, by the letter of the database."""

    def __init__(self, port, cores, secrets):
        self.ours, self.theirs = secrets[:32], secrets[32:]
        self.waiting = {b'p': queue.SimpleQueue(), b'm': queue.SimpleQueue()}
        self.ended = threading.Event()
        for each in range(port, port + cores):
            go(self.accept, socket.create_server(('127.0.0.1', each), backlog=256))

    def accept(self, listener):
        while True:
            connection, _ = listener.accept()
            go(self.look, connection)

    def look(self, connection):
        connection.settimeout(1)
        try:
            said = read(connection, 33)
        except OSError:
            said = b''
        if len(said) != 33 or not hmac.compare_digest(said[:32], self.ours):
            connection.close()
        elif said[32:] == b'e':
            self.ended.set()
        elif said[32:] in self.waiting:
            connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            self.waiting[said[32:]].put(connection)

    def database(self, letter):
        """A connection to one, as the image's connect() gets it."""
        until = time.monotonic() + SECONDS
        while time.monotonic() < until:
            taken = self.waiting[letter].get(timeout=SECONDS)
            taken.settimeout(5)
            try:
                taken.sendall(self.theirs)
                if read(taken, 1) == b'K':
                    taken.settimeout(None)
                    return taken
            except OSError:
                pass  # it had gone while it waited
            taken.close()
        raise TimeoutError

    def stand_for(self, letter):
        """A port at which the shop finds that database."""
        listener = socket.create_server(('127.0.0.1', 0), backlog=256)
        go(self.serve, listener, letter)
        return '127.0.0.1:%d' % listener.getsockname()[1]

    def serve(self, listener, letter):
        while True:
            shop, _ = listener.accept()
            shop.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            go(self.join, shop, letter)

    def join(self, shop, letter):
        try:
            there = self.database(letter)
        except (queue.Empty, TimeoutError):
            shop.close()
            return
        go(carry, shop, there)
        carry(there, shop)


def listens(address):
    host, _, port = address.partition(':')
    try:
        socket.create_connection((host, int(port)), 1).close()
        return True
    except OSError:
        return False


def lead(listener, to):
    while True:
        client, _ = listener.accept()
        try:
            there = socket.create_connection(('127.0.0.1', to))
        except OSError:
            client.close()
            continue
        for end in (client, there):
            end.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        go(carry, client, there)
        go(carry, there, client)


def main():
    threading.stack_size(1 << 18)
    shop, *words = sys.argv[1:]
    said = dict(zip(words[::2], words[1::2]))
    cores = int(said.pop('--cores', 1))
    parked = Parked(int(said.pop('--parked').rpartition(':')[2]), cores,
                    bytes.fromhex(said.pop('--parked-secrets')))
    said['--postgres'], said['--memcached'] = parked.stand_for(b'p'), parked.stand_for(b'm')
    # Windows does not reach the ports of vtr's shop in WSL, which are IPv6's with an IPv4 address.
    doors = {}
    for name in said:
        if name.startswith('--listen'):
            doors[name] = said[name]
            said[name] = '127.0.0.1:%d' % database.free_port()
    began = time.monotonic()
    with subprocess.Popen([shop, *(word for pair in said.items() for word in pair)],
                          preexec_fn=database.ends_with_us(9)) as server:
        while server.poll() is None and not all(listens(said[name]) for name in doors):
            time.sleep(0.05)
        if server.poll() is None:
            for name, door in doors.items():
                host, _, port = door.partition(':')
                go(lead, socket.create_server((host, int(port)), backlog=1024),
                   int(said[name].rpartition(':')[2]))
            print('cores %d' % cores)
            print('address 10.0.2.15 at %d ms since power-on' % (
                (time.monotonic() - began) * 1000), flush=True)
        while server.poll() is None and not parked.ended.wait(0.2):
            pass
        if server.poll() is not None:
            print('shop: it ended with %d' % server.returncode, flush=True)
            return 1
        print('shop: ended', flush=True)
        server.kill()
    return 0


if __name__ == '__main__':
    sys.exit(main())
