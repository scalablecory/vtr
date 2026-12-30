#!/usr/bin/env python3
"""How a server of the suite reaches the databases: at their own ports, with no program between, and
on which addresses ../../database.py lets them listen. No database and no server runs.

Usage: databases_test.py
"""
import contextlib
import glob
import http.server
import io
import json
import os
import pathlib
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
import warmed  # noqa: E402

ELSEWHERE = '192.0.2.7'  # of the databases' machine
DIVISION = types.SimpleNamespace(databases=[0], server=[0, 2])


class Started(Exception):
    """In the place of a start: the words of the server."""


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='databases-test-')
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        self.put(os.environ, VTR_BENCH=self.folder)
        os.environ.pop(database.NOTE, None)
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

    def in_a_machine(self):
        """From here on the databases are in one of their own, as place.take() notes it."""
        name = os.path.join(self.folder, 'place.json')
        with open(name, 'w', encoding='utf-8') as f:
            json.dump({'at': ELSEWHERE, 'address': ELSEWHERE, 'ports': None}, f)
        os.environ[database.NOTE] = name
        os.makedirs(database.run_folder(), exist_ok=True)
        self.replace(conformance.place.Place, way=mock.Mock())
        self.replace(conformance.wire, Wire=lambda way, port: mock.Mock(port=port))

    def words_of(self, shop):
        """What the server is started with; the databases themselves do not start."""
        def started(command, *_, **__):
            raise Started(command)
        shop.data.start, shop.data.sql = lambda: None, lambda text: ''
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
        self.calls_its_own_ports('shop', '127.0.0.1')
        self.in_a_machine()
        self.replace(conformance.place.Place, refuse_faults=lambda _: None)
        self.calls_its_own_ports('shop.exe', ELSEWHERE)
        machine = suite.AsMachine(on_hyperv.HyperV('image'), DIVISION, database.COLD, [])
        machine.data.start, machine.data.sql = lambda: None, lambda text: ''
        seen = []
        self.replace(on_hyperv, Machine=lambda *words: seen.extend(words))
        self.replace(machine, certify=lambda key: None, key_file=lambda: 'key')
        machine.start()
        self.assertEqual(seen[2], [
            '--postgres', '%s:%d' % (ELSEWHERE, machine.data.postgres), '--memcached',
            '%s:%d' % (ELSEWHERE, machine.data.memcached), '--connections', '20'])

    def calls_its_own_ports(self, program, host):
        shop = suite.Measured([program], 'http1', DIVISION, database.COLD, [])
        self.assertNotEqual(shop.data.postgres, shop.data.memcached)
        self.assertEqual(self.words_of(shop), ['%s:%d' % (host, shop.data.postgres),
                                               '%s:%d' % (host, shop.data.memcached)])

    def test_the_conformance_test_has_a_relay_before_each(self):
        shop = conformance.Shop(['shop'])
        for relay in shop.relays:
            self.addCleanup(relay.close)
        self.assertEqual(self.words_of(shop),
                         ['127.0.0.1:%d' % relay.port for relay in shop.relays])
        for relay in shop.relays:
            self.assertNotIn(relay.port, (shop.data.postgres, shop.data.memcached))
            socket.create_connection(('127.0.0.1', relay.port), 5).close()

    def test_the_conformance_test_has_none_before_those_in_a_machine(self):
        self.in_a_machine()
        shop = conformance.Shop(['shop.exe'])
        self.assertEqual(self.words_of(shop), ['%s:%d' % (ELSEWHERE, shop.data.postgres),
                                               '%s:%d' % (ELSEWHERE, shop.data.memcached)])

    def test_a_server_that_does_not_reach_them_in_wsl_is_not_started(self):
        for start in (lambda: suite.Measured(['shop.exe'], 'http1', DIVISION, database.COLD, {}),
                      lambda: conformance.Shop(['shop.exe']),
                      lambda: suite.AsMachine(on_hyperv.HyperV('image'), DIVISION, database.COLD,
                                              {})):
            with self.assertRaisesRegex(database.Missing, 'do not reach databases in WSL: --data'):
                start()
        # A machine that runs in WSL finds them.
        suite.AsMachine(on_hyperv.Here(['image.py']), DIVISION, database.COLD, {})

    def test_what_a_program_of_windows_is_to_know_is_named_to_windows(self):
        """In database.environment_for() alone: one that was forgotten is not seen on Linux."""
        here = database.environment_for('shop', {'A': '1'})
        self.assertEqual({**os.environ, 'A': '1'}, here)
        there = database.environment_for('shop.exe', {'A': '1'})
        self.assertEqual(there, {**here, 'WSLENV': 'A:VTR_BENCH:VTR_DATABASES'})
        said = {os.path.basename(name) for folder in ('.', 'machine', 'servers')
                for name in glob.glob(os.path.join(HERE, '../..', folder, '*.py'))
                if 'WSLENV' in pathlib.Path(name).read_text(encoding='utf-8')}
        self.assertEqual(said, {'database.py'})

    def test_a_measured_start_with_the_settings_of_the_cases_is_refused(self):
        """PostgreSQL itself is asked."""
        for shop in (suite.Measured(['shop'], 'http1', DIVISION, database.COLD, {}),
                     suite.AsMachine(mock.Mock(elsewhere=False), DIVISION, database.COLD, {})):
            asked = []
            self.replace(suite.conformance.Shop, start=lambda shop: None)
            self.replace(shop, certify=lambda key: None, key_file=lambda: 'key')
            shop.data.start = lambda: None
            shop.data.sql = lambda text, asked=asked: asked.append(text) or 'log_statement\n'
            with self.subTest(type(shop).__name__), self.assertRaisesRegex(
                    database.Missing, 'contract.s cases.*: log_statement'):
                shop.start()
            self.assertIn("('log_statement', 'all')", asked[0])
            shop.data.sql = lambda text: ''
            with mock.patch.object(suite.on_hyperv, 'Machine') as machine:
                shop.start()
            self.assertEqual(machine.called, isinstance(shop, suite.AsMachine))

    def test_no_port_is_given_twice(self):
        drawn = iter([21000, 21000, 21001])
        self.replace(database, given=type(database.given)(maxlen=1000))
        self.replace(database.random, randrange=lambda *_: next(drawn))
        # As when nobody has begun to listen at the first one yet.
        self.replace(database.socket, socket=mock.MagicMock())
        self.assertEqual((database.free_port(), database.free_port()), (21000, 21001))

    def test_the_conformance_test_waits_for_the_ports_of_windows_before_each_way(self):
        for program, expected in {'shop.exe': [3001, 3000, 'http1', 2, 'https'],
                                  'shop': ['http1', 'https']}.items():
            waiting, seen = [3001, 3000, 2], []
            if program == 'shop.exe':
                self.in_a_machine()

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
        both.host = ELSEWHERE  # as machine/serve.py says it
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

    def test_postgresqls_log_fits_the_disk(self):
        for gigabytes, more, told in ((12, {}, '4GB'), (11, {}, '3754MB'), (3, {}, '1024MB'),
                                      (3, database.TECHEMPOWER, '1GB'),
                                      (3, {'max_wal_size': '256MB'}, '256MB'),
                                      (2, database.TECHEMPOWER, '682MB')):
            self.replace(database.shutil, disk_usage=lambda name, room=gigabytes << 30: (
                types.SimpleNamespace(total=room) if name == self.folder else None))
            postgres, _ = self.started(database.Databases(more))
            with self.subTest(gigabytes=gigabytes, told=told):
                self.assertIn('-cmax_wal_size=' + told, postgres)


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


class Warmed(unittest.TestCase):
    """The connections of a server that gives each call the next one."""

    def warm(self, uses, idle=(), patience=60):
        """`uses(number)` gives the session of that call and the statements which it sends; `idle`
        are open and send none."""
        log, calls = [], []

        def call(number):
            calls.append(number)
            session, *statements = uses(number)
            for how, sql in statements:
                log.append('%s|LOG:  %s: %s\n' % (session, how, sql))
        shop = mock.MagicMock()
        shop.data.log_size.return_value = 0
        shop.data.log_from = lambda begin: ''.join(log)[begin:]
        shop.rows = lambda _: [{'session': each} for each in
                               {line.partition('|')[0] for line in log} | set(idle)]
        with mock.patch.object(warmed, 'PATIENCE', patience):
            return warmed.warm(shop, [call]), len(calls)

    def test_each_connection_has_sent_every_statement(self):
        # The eighth of eight has its second statement late, long after the others.
        def uses(number):
            return 'c%d' % (number % 8), ('execute s1', 'a'), *(
                [('execute s2', 'b')] if number % 8 != 7 or number > 100 else [])
        opened, calls = self.warm(uses)
        self.assertEqual(len(opened), 8)
        self.assertGreater(calls, 100)

    def test_connections_of_two_kinds_are_both_ready(self):
        opened, _ = self.warm(lambda number: ('r', ('execute s1', 'a')) if number % 2 else
                              ('w', ('execute s1', 'b'), ('execute s2', 'c')))
        self.assertEqual(opened, {'r', 'w'})

    def test_only_what_is_prepared_counts(self):
        """A client asks for the types on one connection, and prepares after some uses."""
        def uses(number):
            how = 'execute s1' if number > 100 or number % 2 else 'execute <unnamed>'
            return 'c%d' % (number % 2), (how, 'a'), *(
                [('statement', 'types')] if number == 0 else [])
        self.assertGreater(self.warm(uses)[1], 100)

    def test_a_connection_that_never_gets_them_is_told(self):
        def uses(number):
            return 'c%d' % (number % 2), ('execute s1', 'a'), *(
                [('execute s2', 'b')] if number % 2 else [])
        with self.assertRaisesRegex(warmed.NotWarm, "1 of the server's 2 connections"):
            self.warm(uses, patience=0)
        with self.assertRaisesRegex(warmed.NotWarm, "1 of the server's 2 connections"):
            self.warm(lambda _: ('c', ('execute s1', 'a')), idle=['i'], patience=0)

    def test_a_connection_made_since_is_told(self):
        log = 'old|LOG:  execute s1: a\nnew|LOG:  statement: begin\n'
        for opened, told in (({'old'}, 'used 1 new'), ({'old', 'new'}, '')):
            with contextlib.redirect_stdout(io.StringIO()) as said:
                warmed.tell_strangers(log, opened)
            self.assertEqual(told in said.getvalue() and bool(said.getvalue()), bool(told))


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
