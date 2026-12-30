#!/usr/bin/env python3
"""How a server of the suite reaches the databases: at their own ports, with no program between, and
on which addresses ../../database.py lets them listen. No database and no server runs.

Usage: databases_test.py
"""
import contextlib
import http.server
import io
import os
import socket
import sys
import tempfile
import threading
import time
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import conformance  # noqa: E402
import database  # noqa: E402
import on_hyperv  # noqa: E402
import suite  # noqa: E402

ELSEWHERE = '127.0.0.2'  # in the place of WSL's own address
DIVISION = types.SimpleNamespace(databases=[0], server=[0, 2])


class Started(Exception):
    """In the place of a start: the words of the server."""


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='databases-test-')
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        self.put(os.environ, VTR_BENCH=self.folder)
        self.replace(database, own_address=lambda: ELSEWHERE)
        for name in ('debs/usr/lib/postgresql/16/bin/postgres', 'debs/usr/bin/memcached',
                     'run/none'):
            name = os.path.join(self.folder, name)
            os.makedirs(os.path.dirname(name))
            with open(name, 'wb'):
                pass

    def put(self, where, **values):
        change = mock.patch.dict(where, values)
        change.start()
        self.addCleanup(change.stop)

    def replace(self, of, **values):
        change = mock.patch.multiple(of, **values)
        change.start()
        self.addCleanup(change.stop)

    def words_of(self, shop):
        """What the server is started with; the databases themselves do not start."""
        def started(command, *_, **__):
            raise Started(command)
        shop.data.start = lambda: None
        self.replace(shop, certify=lambda key: None, key_file=lambda: 'key')
        with (mock.patch.object(conformance.beside, 'Server', started),
              mock.patch.object(conformance.beside, 'path', str),
              mock.patch.object(conformance.subprocess, 'Popen', started),
              mock.patch.object(on_hyperv.HyperV, 'start', started),
              self.assertRaises(Started) as raised):
            shop.start()
        words = raised.exception.args[0]
        return [words[words.index(name) + 1] for name in ('--postgres', '--memcached')]

    def test_every_measured_server_calls_the_databases_at_their_own_ports(self):
        programs = {'shop': '127.0.0.1', 'shop.exe': ELSEWHERE}
        for program, host in programs.items():
            shop = suite.Measured([program], 'http1', DIVISION, database.COLD, [])
            self.assertNotEqual(shop.data.postgres, shop.data.memcached)
            self.assertEqual(self.words_of(shop), ['%s:%d' % (host, shop.data.postgres),
                                                   '%s:%d' % (host, shop.data.memcached)])
        machine = suite.AsMachine(on_hyperv.HyperV('image'), DIVISION, database.COLD, [])
        machine.data.start = lambda: None
        self.assertEqual((machine.data.postgres, machine.data.memcached), (25432, 21211))
        seen = []
        self.replace(on_hyperv, Machine=lambda *words: seen.extend(words))
        self.replace(machine, certify=lambda key: None, key_file=lambda: 'key')
        machine.start()
        self.assertEqual(seen[2], ['--postgres', ELSEWHERE + ':25432', '--memcached',
                                   ELSEWHERE + ':21211', '--connections', '20'])

    def test_the_conformance_test_has_a_relay_before_each(self):
        for program, host in {'shop': '127.0.0.1', 'shop.exe': ELSEWHERE}.items():
            shop = conformance.Shop([program])
            for relay in shop.relays:
                self.addCleanup(relay.close)
            self.assertEqual(self.words_of(shop),
                             ['%s:%d' % (host, relay.port) for relay in shop.relays])
            for relay in shop.relays:
                self.assertNotIn(relay.port, (shop.data.postgres, shop.data.memcached))
                socket.create_connection((host, relay.port), 5).close()

    def test_the_conformance_test_waits_for_the_ports_of_windows_before_each_way(self):
        for program, expected in {'shop.exe': [3001, 3000, 'http1', 2, 'https'],
                                  'shop': ['http1', 'https']}.items():
            waiting, seen = [3001, 3000, 2], []

            def ports(waiting=waiting, seen=seen):
                seen.append(waiting.pop(0))
                return seen[-1]

            def passes(way, *_, seen=seen):
                seen.append(way)
                return True, 0
            with (mock.patch.object(conformance.on_windows, 'waiting_ports', ports),
                  mock.patch.object(conformance.on_windows.time, 'sleep', lambda _: None),
                  mock.patch.object(conformance, 'passes', passes),
                  mock.patch.object(conformance.kept_output, 'Output', mock.MagicMock()),
                  mock.patch.object(conformance.asking, 'can', lambda way: True),
                  mock.patch.object(conformance.signal, 'signal', lambda *_: None),
                  mock.patch.object(sys, 'argv', ['', '--over', 'http1,https',
                                                  '--built-elsewhere', program])):
                self.assertEqual(conformance.main(), 0)
            self.assertEqual(seen, expected)

    def started(self, both):
        """The words of PostgreSQL and of memcached."""
        words = {}
        self.replace(both, spawn=lambda name, args, sig: words.update({name: args}),
                     wait_for=lambda name, there: None)
        both.start_postgres()
        both.start_memcached()
        return words['postgres'], words['memcached']

    def test_they_listen_beyond_this_computer_only_when_somebody_there_calls_them(self):
        postgres, memcached = self.started(database.Databases())
        self.assertIn('-clisten_addresses=127.0.0.1', postgres)
        self.assertNotIn('hba_file', ' '.join(postgres))
        self.assertEqual(memcached[memcached.index('-l') + 1], '127.0.0.1')

        both = database.Databases()
        both.open_to_windows()
        postgres, memcached = self.started(both)
        self.assertIn('-clisten_addresses=127.0.0.1,' + ELSEWHERE, postgres)
        self.assertEqual(memcached[memcached.index('-l') + 1], '127.0.0.1,' + ELSEWHERE)
        name, = (word.partition('=')[2] for word in postgres if word.startswith('-chba_file='))
        with open(name, encoding='ascii') as f:
            # From elsewhere the servers' user alone, and nobody without a password.
            self.assertEqual([line.split() for line in f], [
                ['local', 'all', 'all', 'trust'],
                ['host', 'all', 'all', '127.0.0.1/32', 'scram-sha-256'],
                ['host', 'shop', 'shop', 'all', 'scram-sha-256']])

    def test_a_port_that_a_machine_needs_is_never_changed_for_another(self):
        for host in ('127.0.0.1', ELSEWHERE):
            with socket.create_server((host, 0)) as taken:
                port = taken.getsockname()[1]
                both = database.Databases()
                both.open_to_windows((database.free_port(), port))
                self.addCleanup(both.stop)
                with self.assertRaisesRegex(
                        database.Missing, r'port %d, .* taken by \S.* \(process %d\)' % (
                            port, os.getpid())):
                    both.start()
                self.assertEqual(both.running, {})
                self.assertEqual(both.memcached, port)
                both.stop()
            database.refuse_taken(ELSEWHERE, (port,))  # free again


class Lock(unittest.TestCase):
    def test_who_waits_says_so_once_and_gets_it_when_the_other_has_ended(self):
        name = os.path.join(self.enterContext(tempfile.TemporaryDirectory()), 'lock')
        other, said = database.lock(name, 'it'), io.StringIO()
        with (mock.patch.object(database.time, 'sleep') as slept,
              contextlib.redirect_stderr(said)):
            slept.side_effect = lambda _: slept.call_count == 2 and other.close()
            database.lock(name, 'it').close()
        self.assertEqual(slept.call_count, 2)
        self.assertEqual(said.getvalue(),
                         'waiting for another program: it has it; 120 s at most\n')

    def test_it_waits_as_long_as_it_says_and_no_longer(self):
        name = os.path.join(self.enterContext(tempfile.TemporaryDirectory()), 'lock')
        now = [1000]

        def sleep(seconds):
            now[0] += seconds
        with (mock.patch.object(database, 'time', types.SimpleNamespace(
                monotonic=lambda: now[0], sleep=sleep)), database.lock(name, 'it'),
              contextlib.redirect_stderr(io.StringIO()),
              self.assertRaisesRegex(database.Missing, 'has it, and had for 120 s')):
            database.lock(name, 'it')
        self.assertEqual(now[0], 1120.5)  # the first look after them


class OwnAddress(unittest.TestCase):
    def ask(self, way, address):
        def run(command, **_):
            return types.SimpleNamespace(stdout=way if command[0] == 'wslinfo' else address)
        with mock.patch.object(database.subprocess, 'run', run):
            return database.own_address()

    def test_it_is_the_one_of_the_network_that_windows_and_wsl_have_alone(self):
        its = ('2: eth0: <UP> mtu 1500\n    inet 192.0.2.7/20 brd 192.0.2.255 scope global eth0\n'
               '       valid_lft forever\n')
        self.assertEqual(self.ask('nat\n', its), '192.0.2.7')
        # Else eth0 can be a network with other computers on it.
        for way in ('mirrored\n', 'bridged\n', ''):
            with self.assertRaisesRegex(database.Missing, 'here it says "%s"' % way.strip()):
                self.ask(way, its)
        with self.assertRaisesRegex(database.Missing, 'no address at eth0'):
            self.ask('nat\n', '')


class HashesTest(unittest.TestCase):
    """The case of the contract about password hashes, against a server that is made up here: its
    hashes take 0.3 s together, and in the rounds that it is told every other call takes 50 ms."""

    def case_with(self, *slow):
        """Whether the case passes, and how many rounds it asked."""
        rounds = []

        class Nothing(http.server.BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'
            wbufsize = -1  # one piece, or the second waits 40 ms for the client's word

            def do_GET(self):  # pylint: disable=invalid-name
                time.sleep(0.05 if len(rounds) in slow else 0)
                self.send_response(404)
                self.send_header('Content-Length', '2')
                self.end_headers()
                self.wfile.write(b'{}')

            def log_message(self, *_):
                pass

        @contextlib.contextmanager
        def asking_many(customers, *_):
            rounds.append(len(customers))
            pairs = [socket.socketpair() for _ in customers]

            def answer():
                for _, there in pairs:
                    there.sendall(b'HTTP/1.1 401 Unauthorized\r\n\r\n')
            timer = threading.Timer(0.3, answer)
            timer.start()
            try:
                yield [here for here, _ in pairs]
            finally:
                timer.join()
                for each in (each for pair in pairs for each in pair):
                    each.close()
        with http.server.ThreadingHTTPServer(('127.0.0.1', 0), Nothing) as server:
            threading.Thread(target=server.serve_forever).start()
            case = conformance.Database('test_password_hashes_hold_up_no_other_call')
            with (mock.patch.object(conformance, 'shop', types.SimpleNamespace(
                    port=server.server_address[1])),
                  mock.patch.object(case, 'asking_many', asking_many),
                  contextlib.redirect_stdout(io.StringIO())):
                result = unittest.TestResult()
                case.run(result)
            server.shutdown()
        self.assertEqual(result.errors, [])
        return not result.failures, len(rounds)

    def test_a_server_whose_other_calls_wait_for_hashes_each_time_fails(self):
        self.assertEqual(self.case_with(1, 2, 3), (False, 3))

    def test_one_slow_round_is_the_computers(self):
        self.assertEqual(self.case_with(1, 2), (True, 3))
        self.assertEqual(self.case_with(), (True, 1))


if __name__ == '__main__':
    unittest.main()
