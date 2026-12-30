#!/usr/bin/env python3
"""How often a server waited for PostgreSQL (../../trips.py), as ../../asking.py's relay sees it and
as a capture of the databases' machine does (../../machine/wire.py). A stand-in answers for
PostgreSQL, and a program of a few lines is the server.

Usage: trips_test.py
"""
import base64
import contextlib
import os
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
import unittest
from unittest import mock

SUITE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path[:0] = [SUITE, os.path.join(SUITE, 'machine')]
import asking  # noqa: E402
import control  # noqa: E402
import trips  # noqa: E402
import wire  # noqa: E402

HELD = 0.1


def message(kind, data=b''):
    return kind + struct.pack('>I', 4 + len(data)) + data


ASK = message(b'B', b'x' * 20) + message(b'E') + message(b'S')  # a statement and its Sync
ANSWER = message(b'D', b'row') + message(b'Z', b'I')
STARTUP = struct.pack('>IIH', 10, 196608, 0)
SIGNED_IN = message(b'R', bytes(4)) + message(b'Z', b'I')

# The server: what it does on its connections, `a` and `b`. hear() waits for one whole answer.
SERVER = '''
import os, signal, socket, sys
ask, size, startup = bytes.fromhex(sys.argv[2]), int(sys.argv[3]), bytes.fromhex(sys.argv[4])
def connect():
    return socket.create_connection(('127.0.0.1', int(sys.argv[1])))
def hear(line, size=size):
    while size:
        size -= len(line.recv(size))
a, b = connect(), connect()
for line in (a, b):  # as after a call before
    line.sendall(ask)
    hear(line)
print('ready', flush=True)
sys.stdin.readline()
'''


class PostgreSQL:
    """Answers each Sync, and what begins a connection."""

    def __init__(self):
        self.listener = socket.create_server(('127.0.0.1', 0))
        self.port = self.listener.getsockname()[1]
        asking.Relay.start(self.accept)

    def accept(self):
        with contextlib.suppress(OSError):
            while True:
                asking.Relay.start(self.serve, self.listener.accept()[0])

    @staticmethod
    def serve(line):
        came = b''
        with line, contextlib.suppress(OSError):
            while piece := line.recv(65536):
                came += piece
                if came.startswith(STARTUP):
                    came = came[len(STARTUP):]
                    line.sendall(SIGNED_IN)
                while came.count(ASK) and came.startswith(ASK):
                    came = came[len(ASK):]
                    line.sendall(ANSWER)


class ByTheRelay(unittest.TestCase):
    def count(self, does, across=True, stops=0):
        """`stops`: for so many seconds, once the server has stopped itself."""
        postgres = PostgreSQL()
        with (contextlib.closing(postgres.listener),
              contextlib.closing(asking.Relay(postgres.port)) as relay,
              subprocess.Popen([sys.executable, '-c', SERVER + does, str(relay.port), ASK.hex(),
                                str(len(ANSWER)), STARTUP.hex()], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE) as server):
            self.assertIn('stood still', relay.unseen)
            relay.pid = server.pid
            self.assertIsNone(relay.unseen)
            try:
                self.assertEqual(server.stdout.readline(), b'ready\n')
                with relay.holding(HELD), relay.counting(across) as its:
                    server.stdin.write(b'\n')
                    server.stdin.flush()
                    if stops:
                        os.waitpid(server.pid, os.WUNTRACED)
                        time.sleep(stops)
                        server.send_signal(signal.SIGCONT)
                    self.assertEqual(server.wait(20), 0)
                return its.most()
            finally:
                server.kill()

    def test_what_is_asked_in_one_go_is_one_trip(self):
        self.assertEqual(self.count(''), 0)
        self.assertEqual(self.count('a.sendall(ask * 500); hear(a, 500 * size)'), 1)
        self.assertEqual(self.count('a.sendall(ask); b.sendall(ask); hear(b); hear(a)'), 1)

    def test_a_server_that_waits_once_more_is_found(self):
        for does in ('a.sendall(ask); hear(a); a.sendall(ask); hear(a)',
                     'a.sendall(ask); hear(a); b.sendall(ask); hear(b)',
                     # The rest of them after the first answer.
                     'a.sendall(ask * 64); hear(a); a.sendall(ask * 400); hear(a, 463 * size)'):
            with self.subTest(does):
                self.assertEqual(self.count(does), 2)
        self.assertEqual(self.count('for _ in range(5): a.sendall(ask); hear(a)'), 5)

    def test_a_server_that_is_stopped_has_not_waited(self):
        """However long, and wherever: before it sends, in the middle of that, and after it."""
        stop = 'os.kill(os.getpid(), signal.SIGSTOP); '
        for does in (stop + 'a.sendall(ask * 9); hear(a, 9 * size)',
                     'a.sendall(ask * 4); ' + stop + 'a.sendall(ask * 5); hear(a, 9 * size)',
                     'a.sendall(ask[:9]); ' + stop + 'a.sendall(ask[9:]); hear(a)',
                     'a.sendall(ask); ' + stop + 'b.sendall(ask); hear(a); hear(b)',
                     'a.sendall(ask); ' + stop + 'hear(a)'):
            with self.subTest(does):
                self.assertEqual(self.count(does, stops=10 * HELD), 1)
        self.assertEqual(self.count('a.sendall(ask); hear(a); ' + stop + 'a.sendall(ask); hear(a)',
                                    stops=10 * HELD), 2)

    def test_a_connection_opened_meanwhile_counts_if_the_call_used_it(self):
        opens = 'c = connect(); c.sendall(startup); hear(c, %d); ' % len(SIGNED_IN)
        self.assertEqual(self.count(opens + 'a.sendall(ask); hear(a)'), 1)
        self.assertEqual(self.count(opens + 'c.sendall(ask); hear(c)'), 2)

    def test_an_answer_waits_until_all_that_was_sent_is_read(self):
        """The relay's own threads can be late too."""
        with (contextlib.closing(asking.Relay(1)) as relay, relay.counting()):
            ours, its = socket.socketpair()
            with ours, its:
                relay.servers[ours] = False
                its.sendall(ASK)
                self.assertEqual(relay.in_order(ours, ANSWER, True), ANSWER)
                ours.recv(65536)
                self.assertEqual(relay.in_order(ours, ANSWER, True), b'')
                self.assertEqual(its.recv(65536), ANSWER)

    def test_calls_at_once_have_nothing_to_do_with_each_other(self):
        does = 'a.sendall(ask); hear(a); b.sendall(ask); hear(b)'
        self.assertEqual(self.count(does, across=False), 1)


class SignIn(unittest.TestCase):
    def test_a_password_and_a_question_for_tls_are_trips(self):
        its = trips.Trips()
        its.opened('c')
        for asked, said in ((struct.pack('>II', 8, 80877103), b'N'), (STARTUP, message(b'R')),
                            (message(b'p', b'name'), message(b'R')),
                            (message(b'p', b'proof'), message(b'R') + message(b'Z', b'I')),
                            (ASK, ANSWER)):
            its.asked('c', asked)
            its.went('c', said)
            its.arrived('c')
        self.assertEqual(its.most(), 5)

    def test_nobody_waits_in_the_middle_of_a_message(self):
        its = trips.Trips()
        its.asked('a', ASK + ASK[:-2])
        its.went('a', ANSWER)
        its.arrived('a')
        its.asked('a', ASK[-2:])
        self.assertEqual(its.most(), 1)

    def test_an_answer_to_a_call_before_is_none_to_this_one(self):
        its = trips.Trips()
        for trip in (1, 2):
            its.went('a', ANSWER)
            its.arrived('a')
            its.asked('a', ASK)
            self.assertEqual(its.most(), trip)


def frame(to_server, number, said, data=b'', flags=16, port=7):
    ends = (5432, port) if to_server else (port, 5432)
    tcp = struct.pack('>HHIIBBHHH', *ends, number, said, 5 << 4, flags, 100, 0, 0) + data
    hosts = [bytes([10, 0, 0, 3]), bytes([10, 0, 0, 2])]
    ip = struct.pack('>BBHHHBBH', 0x45, 0, 20 + len(tcp), 0, 0, 64, 6, 0) + b''.join(
        hosts if to_server else hosts[::-1])
    return bytes(14) + ip + tcp


def file_of(frames):
    return struct.pack('<IHHiIII', wire.PCAP, 2, 4, 0, 0, 262144, 1) + b''.join(
        struct.pack('<IIII', 0, 0, len(each), len(each)) + each for each in frames)


def count(*frames):
    its = trips.Trips()
    wire.order_of(file_of(frames), 5432, its)
    return its.most()


class ByACapture(unittest.TestCase):
    def test_what_was_asked_with_an_answer_in_hand_is_a_trip_more(self):
        one, two = len(ASK), len(ANSWER)
        asked, said = frame(False, 100, 900, ASK), frame(True, 900, 100 + one, ANSWER)
        self.assertEqual(count(asked, said), 1)
        self.assertEqual(count(asked, said, frame(False, 100 + one, 900 + two, ASK)), 2)
        # Sent before it had come: the two crossed.
        self.assertEqual(count(asked, said, frame(False, 100 + one, 900, ASK)), 1)
        # On another connection nothing tells that.
        self.assertEqual(count(asked, said, frame(False, 5, 5, ASK, port=8)), 2)

    def test_the_file_comes_from_the_machine(self):
        class Way:
            """In place of control.Control."""
            def run(self, *command, **_):
                if command[0] == 'base64':
                    return base64.b64encode(file_of([frame(False, 100, 900, ASK)])).decode()
                return 'default via 10.0.0.1 dev eth0\n' if 'default' in command else ''
        its = wire.Wire(Way(), 5432)
        with mock.patch.object(wire, 'SETTLES', 0):
            with its.counting() as counted:
                pass
            with its.noting() as noted:
                pass
        self.assertEqual((counted.most(), noted), (1, ASK))

    def test_what_was_sent_twice_or_came_too_early_is_asked_once(self):
        start, more = 2**32 - 5, 4  # the numbers begin again at 0 in the middle
        nothing = frame(False, start, 900)
        first, rest = frame(False, start, 900, ASK[:9]), frame(False, more, 900, ASK[9:])
        said = frame(True, 900, len(ASK) - 5, ANSWER)
        again = frame(False, start, 900 + len(ANSWER), ASK)
        self.assertEqual(count(nothing, rest, first, rest, said, again), 1)
        self.assertEqual(count(first, rest, said, again), 1)
        with self.assertRaisesRegex(control.Lost, 'missed something'):
            count(first, frame(False, more + 1, 900, ASK[10:]))
        # What nobody saw go is told by who has it.
        end = len(ASK) - 5
        for lost in (first, rest, again), (first, rest, frame(True, 900, end + 5)):
            with self.assertRaisesRegex(control.Lost, 'missed something'):
                count(*lost)
        self.assertEqual(count(first, rest, frame(False, end, 900, flags=17),
                               frame(True, 900, end + 1)), 1)

    def test_a_connection_that_begins_there_is_signed_in(self):
        one, two = len(STARTUP), len(SIGNED_IN)
        begins = (frame(False, 99, 0, flags=2), frame(True, 899, 100, flags=18),
                  frame(False, 100, 900, STARTUP), frame(True, 900, 100 + one, SIGNED_IN))
        self.assertEqual(count(*begins), 0)
        self.assertEqual(count(*begins, frame(False, 100 + one, 900 + two, ASK)), 2)


if __name__ == '__main__':
    threading.excepthook = lambda args: sys.exit(args)
    unittest.main()
