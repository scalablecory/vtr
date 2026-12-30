#!/usr/bin/env python3
"""The shop's image in QEMU, started by image.py, with the databases' side played here: what a
machine must do for whoever starts it (on_hyperv.py), and that both ways to a database lead there.
What the shop answers is conformance.py's to say.

usage: shop_image_test.py IMAGE [unittest's words]"""
import http.client
import json
import os
import pathlib
import random
import re
import select
import signal
import socket
import subprocess
import sys
import threading
import time
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import image as starter  # noqa: E402

START = 60  # seconds, on a busy computer
JOINERS, MACHINES = os.urandom(32), os.urandom(32)
IMAGE = ''


def free_ports(count):
    taken = [socket.create_server(('127.0.0.1', 0)) for _ in range(count)]
    ports = [each.getsockname()[1] for each in taken]
    for each in taken:
        each.close()
    return ports


def ports_in_a_row(count, among=range(49152, 65000)):
    """The first of so many that are free."""
    while True:
        first = random.choice(among)
        taken = []
        try:
            for port in range(first, first + count):
                taken.append(socket.create_server(('127.0.0.1', port)))
            return first
        except OSError:
            pass
        finally:
            for each in taken:
                each.close()


def read(connection, size):
    """So many bytes, or fewer when the other side ends."""
    out = b''
    while len(out) < size and (piece := connection.recv(size - len(out))):
        out += piece
    return out


def is_startup(message):
    """Whether PostgreSQL's first message begins so: its length, and the protocol's number."""
    return len(message) == 8 and message[4:] == b'\0\3\0\0'


class Machine:
    """The image as it runs, and all that it said."""

    def __init__(self, *words):
        self.said, self.more = [], threading.Condition()
        self.process = subprocess.Popen(
            [sys.executable, str(HERE.parent / 'image.py'), IMAGE, *words],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.reader = threading.Thread(target=self.listen, daemon=True)
        self.reader.start()

    def listen(self):
        for line in self.process.stdout:
            with self.more:
                self.said.append(line.decode(errors='replace').rstrip())
                self.more.notify_all()
        with self.more:
            self.said.append(None)
            self.more.notify_all()

    def line(self, pattern, within=START):
        """The first line that is one of this form."""
        def found():
            return next((line for line in self.said if line and re.fullmatch(pattern, line)), None)
        with self.more:
            self.more.wait_for(lambda: found() or None in self.said, within)
            if not found():
                raise AssertionError('no line %r in: %s' % (pattern, self.said[-12:]))
            return found()

    def end(self):
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)
        self.process.wait(20)
        self.reader.join(20)
        self.process.stdout.close()


class ShopImage(unittest.TestCase):
    def start(self, *words):
        machine = Machine(*words)
        self.addCleanup(machine.end)
        return machine

    def call(self, port):
        connection = socket.create_connection(('127.0.0.1', port), 10)
        self.addCleanup(connection.close)
        return connection

    def test_a_joiner_that_knows_the_secret_brings_the_databases_and_ends_the_machine(self):
        web, parked = free_ports(2)
        machine = self.start(
            '--listen', '127.0.0.1:%d' % web, '--connections', '4', '--parked',
            '127.0.0.1:%d' % parked, '--parked-secrets', (JOINERS + MACHINES).hex())
        # All ports listen from this line on: nothing here tries twice.
        machine.line(r'address 10\.0\.2\.15 at \d+ ms since power-on')
        client = http.client.HTTPConnection('127.0.0.1', web, timeout=20)
        self.addCleanup(client.close)
        client.request('GET', '/plaintext')
        self.assertEqual(client.getresponse().read(), b'Hello, World!')

        stranger = self.call(parked)
        stranger.sendall(MACHINES + b'p')
        self.assertEqual(read(stranger, 1), b'')

        joiner = self.call(parked)
        joiner.sendall(JOINERS + b'p')
        client.request('GET', '/db')
        self.assertEqual(read(joiner, 32), MACHINES)
        joiner.sendall(b'K')
        self.assertTrue(is_startup(read(joiner, 8)))
        joiner.close()  # at its end the shop waits up to 10 s for a request that has no answer yet
        self.assertGreaterEqual(client.getresponse().status, 500)

        last = self.call(parked)
        last.sendall(JOINERS + b'e')
        told = time.monotonic()
        last.close()
        machine.line('shop: ended', 20)
        self.assertLess(time.monotonic() - told, 8)  # it would be 10 s after the last connection
        machine.process.wait(20)  # and the computer is off
        text = '\n'.join(line for line in machine.said if line)
        for secret in (JOINERS, MACHINES):
            self.assertNotIn(secret.hex(), text)

    def each_core_says_how_long_it_computes(self, web, cores):
        """Little of the time while nobody calls, and more for one core while somebody does."""
        client = http.client.HTTPConnection('127.0.0.1', web, timeout=20)
        self.addCleanup(client.close)

        def ask(path):
            client.request('GET', path)
            return client.getresponse().read()

        def shares(meanwhile):
            before = json.loads(ask('/counters'))['busy_ns']
            meanwhile()
            after = json.loads(ask('/counters'))['busy_ns']
            self.assertEqual((len(before), len(after)), (cores, cores))
            for (_, first), (_, last) in zip(before, after):
                self.assertGreater(last - first, 0.9e9)  # each core's clock went on
            return [(busy - was) / (last - first)
                    for (was, first), (busy, last) in zip(before, after)]

        def call_for_a_second():
            until = time.monotonic() + 1
            while time.monotonic() < until:
                ask('/plaintext')

        idle, called = shares(lambda: time.sleep(1)), shares(call_for_a_second)
        self.assertTrue(all(0 < share < 0.3 for share in idle), idle)
        self.assertTrue(all(0 < share <= 1 for share in called), called)
        self.assertGreater(max(called), 2 * max(idle), (idle, called))

    def test_on_four_cores_each_has_a_port_for_the_joiner_and_one_word_ends_all(self):
        web, = free_ports(1)
        first = ports_in_a_row(4)
        machine = self.start(
            '--cores', '4', '--listen', '127.0.0.1:%d' % web, '--parked', '127.0.0.1:%d' % first,
            '--parked-secrets', (JOINERS + MACHINES).hex())
        machine.line(r'address 10\.0\.2\.15 at \d+ ms since power-on')
        lines = [line for line in machine.said if re.match('cores|address', line)]
        self.assertEqual(lines[0], 'cores 4')
        self.each_core_says_how_long_it_computes(web, 4)

        joiners = [self.call(first + core) for core in range(4)]
        for joiner in joiners:
            joiner.sendall(JOINERS + b'p')
        time.sleep(1.5)  # what a stranger said would have ended after a second
        self.assertEqual(select.select(joiners, [], [], 0)[0], [])
        # Whichever core a connection comes to, it takes what waits there. The network deals them
        # out by their ports: 40 of them do not all come to fewer than three cores.
        asked = set()
        for _ in range(40):
            client = http.client.HTTPConnection('127.0.0.1', web, timeout=20)
            self.addCleanup(client.close)
            client.request('GET', '/counters')
            answer = client.getresponse()
            self.assertEqual(answer.status, 200)  # 503 when one core does not say what it counted
            self.assertEqual(json.load(answer)['postgres']['open'], 0)
            client.request('GET', '/db')
            for joiner in select.select([each for each in joiners if each not in asked], [], [],
                                        0.3)[0]:
                self.assertEqual(read(joiner, 32), MACHINES)
                asked.add(joiner)
            if len(asked) > 2:
                break
        self.assertGreater(len(asked), 2)

        for joiner in joiners:
            joiner.close()
        # While connections wait at the other cores nothing but the word ends those. Three for each,
        # since a call above may still take one.
        for core in (0, 1, 2) * 3:
            self.call(first + core).sendall(JOINERS + b'p')
        time.sleep(1.5)
        last = self.call(first + 3)
        last.sendall(JOINERS + b'e')
        last.close()
        machine.line('shop: ended', 20)
        machine.process.wait(20)
        # All were to end, so nobody is told that others may go on.
        self.assertNotIn('others may still serve', '\n'.join(filter(None, machine.said)))

    def test_without_a_joiner_it_calls_the_databases_itself(self):
        with socket.create_server(('127.0.0.1', 0)) as postgres:
            postgres.settimeout(START)
            web, memcached = free_ports(2)
            self.start('--listen', '127.0.0.1:%d' % web, '--connections', '1', '--postgres',
                       '127.0.0.1:%d' % postgres.getsockname()[1], '--memcached',
                       '127.0.0.1:%d' % memcached).line(r'address .* ms since power-on')
            client = http.client.HTTPConnection('127.0.0.1', web, timeout=20)
            self.addCleanup(client.close)
            client.request('GET', '/db')
            connection, _ = postgres.accept()
            with connection:
                connection.settimeout(20)
                self.assertTrue(is_startup(read(connection, 8)))

    def test_words_that_are_none_of_its_own_are_told_and_end_it(self):
        web, parked = free_ports(2)
        machine = self.start(
            '--listen', '127.0.0.1:%d' % web, '--postgres', '127.0.0.1:5432', '--parked',
            '127.0.0.1:%d' % parked, '--parked-secrets', (JOINERS + MACHINES).hex())
        machine.line('shop: start this image with image.py.*')
        machine.line('shop: ended')
        machine.process.wait(20)

    def test_several_cores_have_no_ports_for_the_joiner_below_49152(self):
        web, = free_ports(1)
        machine = self.start('--cores', '2', '--listen', '127.0.0.1:%d' % web, '--parked',
                             '127.0.0.1:%d' % ports_in_a_row(2, range(20000, 32000)),
                             '--parked-secrets', (JOINERS + MACHINES).hex())
        machine.line('shop: with --parked a machine has 8 processors at most.*from 49152 on')
        machine.line('shop: ended')
        machine.process.wait(20)

    def test_the_words_are_written_where_the_image_reads_them(self):
        room = starter.MARK.ljust(starter.MARK_ROOM, b'\0') + bytes(starter.ROOM) + starter.END
        made = starter.written_into(b'before' + room + b'after', ['--listen', 'here'])
        self.assertEqual(len(made), len(b'before' + room + b'after'))
        self.assertTrue(made.startswith(b'before' + starter.MARK))
        self.assertTrue(made.endswith(starter.END + b'after'))
        self.assertIn(b'\0--listen\0here\0\0', made)
        longest = 'x' * (starter.ROOM - 2)
        starter.written_into(room, [longest])
        for image, words in ((room, [longest + 'x']), (room, ['']), (room + room, ['a']),
                             (b'none', ['a']), (room[:-1] + b'\2', ['a'])):
            with self.assertRaises(starter.Wrong):
                starter.written_into(image, words)

    def test_the_addresses_are_those_of_the_machine(self):
        words, ports = starter.for_the_machine(
            ['--listen', '127.0.0.1:81', '--listen-tls', '127.0.0.1:82', '--parked',
             '127.0.0.1:83', '--postgres', '127.0.0.1:84', '--memcached', '10.1.1.1:85'])
        self.assertEqual(ports, [81, 82, 83])
        self.assertEqual(words[1::2], ['0.0.0.0:81', '0.0.0.0:82', '0.0.0.0:83', '10.0.2.2:84',
                                       '10.1.1.1:85'])
        self.assertIn('hostfwd=udp:127.0.0.1:82-:82', starter.network(ports))
        self.assertEqual(starter.for_the_machine(
            ['--listen', '127.0.0.1:81', '--parked', '127.0.0.1:50000'], 3)[1],
            [81, 50000, 50001, 50002])


if __name__ == '__main__':
    IMAGE = sys.argv.pop(1)
    unittest.main()
