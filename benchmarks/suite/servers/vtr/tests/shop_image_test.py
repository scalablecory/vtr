#!/usr/bin/env python3
"""The shop's image in QEMU, started by image.py, with PostgreSQL's side played here: what a machine
must do for whoever starts it (on_hyperv.py), and that it calls the database itself. What the shop
answers is conformance.py's to say.

usage: shop_image_test.py IMAGE [unittest's words]"""
import contextlib
import http.client
import json
import pathlib
import re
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
IMAGE = ''


def free_ports(count):
    taken = [socket.create_server(('127.0.0.1', 0)) for _ in range(count)]
    ports = [each.getsockname()[1] for each in taken]
    for each in taken:
        each.close()
    return ports


def read(connection, size):
    """So many bytes, or fewer when the other side ends."""
    out = b''
    while len(out) < size and (piece := connection.recv(size - len(out))):
        out += piece
    return out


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

    def client(self, port):
        client = http.client.HTTPConnection('127.0.0.1', port, timeout=20)
        self.addCleanup(client.close)
        return client

    def ends_by_a_call(self, machine, port):
        """And the computer is off."""
        with socket.create_connection(('127.0.0.1', port), 10) as line:
            line.settimeout(20)
            self.assertEqual(line.recv(1), b'')
        machine.line('shop: ended', 20)
        machine.process.wait(20)

    def test_it_calls_the_database_itself_and_the_first_call_to_its_last_port_ends_it(self):
        with socket.create_server(('127.0.0.1', 0)) as postgres:
            postgres.settimeout(START)
            web, end, memcached = free_ports(3)
            machine = self.start(
                '--listen', '127.0.0.1:%d' % web, '--end-at', '127.0.0.1:%d' % end,
                '--connections', '1', '--postgres', '127.0.0.1:%d' % postgres.getsockname()[1],
                '--memcached', '127.0.0.1:%d' % memcached)
            # All ports listen from this line on: nothing here tries twice.
            machine.line(r'address 10\.0\.2\.15 at \d+ ms since power-on')
            client = self.client(web)
            client.request('GET', '/plaintext')
            self.assertEqual(client.getresponse().read(), b'Hello, World!')
            client.request('GET', '/db')
            connection, _ = postgres.accept()
            with connection:
                connection.settimeout(20)
                # PostgreSQL's first message: its length, and the protocol's number.
                first = read(connection, 8)
                self.assertEqual((len(first), first[4:]), (8, b'\0\3\0\0'))
            self.assertGreaterEqual(client.getresponse().status, 500)
            client.close()
            self.ends_by_a_call(machine, end)

    def each_core_says_how_long_it_computes(self, web, cores):
        """Little of the time while nobody calls, and more for one core while somebody does."""
        client = self.client(web)

        def ask(path, fields=None):
            client.request('GET', path, headers=fields or {})
            answer = client.getresponse()
            self.assertEqual(answer.status, 200)  # 503 when one core does not say what it counted
            return answer.read()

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
            while (begun := time.monotonic()) < until:
                ask('/plaintext')
                took.append(time.monotonic() - begun)

        took = []
        idle, called = shares(lambda: time.sleep(1)), shares(call_for_a_second)
        # A call that stands still for most of the second leaves the machine idle too.
        said = 'idle %s, called %s; %d calls, the longest %.0f ms, after %.0f ms' % (
            idle, called, len(took), 1000 * max(took), 1000 * sum(took[:took.index(max(took))]))
        self.assertTrue(all(0 < share < 0.3 for share in idle), said)
        self.assertTrue(all(0 < share <= 1 for share in called), said)
        self.assertGreater(max(called), 2 * max(idle), said)

        def did():
            its = json.loads(ask('/counters'))['machine']
            self.assertEqual(len(its['cores']), cores)
            return its['frames_between_cores'], its['cores']

        def of_all(now, name):
            return sum(core[name] for core in now[1])
        before = did()
        with contextlib.ExitStack() as more:
            for _ in range(12):
                more.enter_context(socket.create_connection(('127.0.0.1', web)))
            time.sleep(0.5)  # QEMU takes a connection before the machine has it
            for _ in range(100):
                ask('/plaintext')
            # The shop ends this client's connection, and the client opens another: the ended one,
            # which the machine still knows for a minute, is none that it has.
            ask('/plaintext', {'Connection': 'close'})
            self.assertIsNone(client.sock)
            after = did()
        self.assertEqual(of_all(after, 'connections') - of_all(before, 'connections'), 12)
        # Four cores that choose by a hash give all 13 to one of them once in 16 million times.
        self.assertGreater(sum(core['connections'] > 0 for core in after[1]), 1, after)
        for name in ('frames_received', 'frames_sent', 'passes'):
            self.assertGreaterEqual(of_all(after, name) - of_all(before, name), 100, name)
        self.assertGreater(after[0], before[0])
        # Each core's own: the same numbers for all would be those of one of them. One number
        # alone can be equal by chance on two cores that only look for questions.
        self.assertEqual(len({tuple(core.values()) for core in after[1]}), cores, after)
        for name in ('passes', 'sleeps', 'interrupts'):  # each core wakes to look for questions
            for was, now in zip(before[1], after[1], strict=True):
                self.assertGreater(now[name], was[name], (name, before, after))

    def test_on_four_cores_one_call_ends_all(self):
        web, end, postgres, memcached = free_ports(4)
        machine = self.start(
            '--cores', '4', '--listen', '127.0.0.1:%d' % web, '--end-at', '127.0.0.1:%d' % end,
            '--postgres', '127.0.0.1:%d' % postgres, '--memcached', '127.0.0.1:%d' % memcached)
        machine.line(r'address 10\.0\.2\.15 at \d+ ms since power-on')
        lines = [line for line in machine.said if re.match('cores|address', line)]
        self.assertEqual(lines[0], 'cores 4')
        self.each_core_says_how_long_it_computes(web, 4)
        self.ends_by_a_call(machine, end)
        # All were to end, so nobody is told that others may go on.
        self.assertNotIn('others may still serve', '\n'.join(filter(None, machine.said)))

    def test_words_that_are_none_of_its_own_are_told_and_end_it(self):
        web, = free_ports(1)
        machine = self.start(
            '--listen', '127.0.0.1:%d' % web, '--postgres', '127.0.0.1:5432', '--memcached',
            '127.0.0.1:11211', '--parked', '127.0.0.1:5900')
        machine.line('shop: start this image with image.py.*')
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

    def test_what_the_machine_has_stands_before_the_words_of_the_shop(self):
        shop = ['--listen', '127.0.0.1:81']
        self.assertEqual(starter.the_machine(shop), (1, 1024, shop))
        self.assertEqual(starter.the_machine(['--cores', '4', *shop]), (4, 1024, shop))
        self.assertEqual(starter.the_machine(['--memory', '4096', '--cores', '2', *shop]),
                         (2, 4096, shop))
        self.assertEqual(starter.the_machine([*shop, '--cores', '4']),
                         (1, 1024, [*shop, '--cores', '4']))

    def test_the_addresses_are_those_of_the_machine(self):
        words, ports = starter.for_the_machine(
            ['--listen', '127.0.0.1:81', '--listen-tls', '127.0.0.1:82', '--end-at',
             '127.0.0.1:83', '--postgres', '127.0.0.1:84', '--memcached', '10.1.1.1:85'])
        self.assertEqual(ports, [81, 82, 83])
        self.assertEqual(words[1::2], ['0.0.0.0:81', '0.0.0.0:82', '0.0.0.0:83', '10.0.2.2:84',
                                       '10.1.1.1:85'])
        self.assertIn('hostfwd=udp:127.0.0.1:82-:82', starter.network(ports))


if __name__ == '__main__':
    IMAGE = sys.argv.pop(1)
    unittest.main()
