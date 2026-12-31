#!/usr/bin/env python3
"""../../beside.py with a beside.exe that is made up: a server on Windows whose start does not come
to an end says at once, or when the patience is over, what was missing. Nothing runs on Windows.

Usage: beside_test.py
"""
import os
import re
import socket
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '../..'))
import beside  # noqa: E402
import database  # noqa: E402
import on_windows  # noqa: E402

# Says what its first argument has of "ports are there" ('L', whether HTTP/3's is too), and which
# ports it has on Windows when it is asked for them.
STARTER = '''
import struct, sys
HEAD = struct.Struct('<IcI')
def send(number, kind, body):
    sys.stdout.buffer.write(HEAD.pack(number, kind, len(body)) + body)
    sys.stdout.buffer.flush()
if %r is not None:
    send(0, b'L', %r)
while len(head := sys.stdin.buffer.read(HEAD.size)) == HEAD.size:
    number, kind, length = HEAD.unpack(head)
    sys.stdin.buffer.read(length)
    if kind == b'P':
        send(number, b'P', struct.pack('<4i', 501, 502, 503, 99))
'''


class Test(unittest.TestCase):
    def setUp(self):
        for where, name in ((beside, 'starter'), (beside, 'path'), (beside.subprocess, 'Popen')):
            self.addCleanup(setattr, where, name, getattr(where, name))
        self.started, real = [], subprocess.Popen

        def start(words, **options):
            self.words, self.passed_on = words, options['env']['WSLENV']
            self.started.append(real([sys.executable, '-c', self.program],
                                     **{**options, 'cwd': None}))
            return self.started[-1]
        beside.starter, beside.path, beside.subprocess.Popen = str, str, start
        self.ports = [database.free_port() for _ in range(3)]
        self.log = tempfile.TemporaryFile()  # noqa: SIM115 - for the whole case
        self.addCleanup(self.log.close)

    def server(self, says):
        self.program = STARTER % (says, says)
        server = beside.Server(['shop.exe'], self.ports, self.log, {}, [2])
        self.addCleanup(server.kill)
        return server

    def until(self, server, says):
        """What the server says of its start, once it is `says`, or after five seconds."""
        limit = time.monotonic() + 5
        while not server.heard().startswith(says) and time.monotonic() < limit:
            time.sleep(0.01)
        return server.heard()

    def test_a_port_that_somebody_has_here_ends_the_start_before_windows_hears_of_it(self):
        for place, kind in ((0, socket.SOCK_STREAM), (1, socket.SOCK_STREAM),
                            (2, socket.SOCK_STREAM), (2, socket.SOCK_DGRAM)):
            with self.subTest(place=place, kind=kind), socket.socket(type=kind) as other:
                other.bind(('127.0.0.1', self.ports[place]))
                if kind == socket.SOCK_STREAM:
                    other.listen()
                with self.assertRaisesRegex(OSError, 'port %d of 127.0.0.1 in WSL'
                                            % self.ports[place]):
                    self.server(b'\1')
                self.assertEqual(self.started, [])
        self.assertTrue(self.until(self.server(b'\1'), 'all'))  # and leaves none of them taken

    def test_one_that_says_nothing_is_told_from_one_without_a_udp_port(self):
        self.assertEqual(self.server(None).heard(),
                         'beside.exe has not found all of its TCP ports so far '
                         '(127.0.0.1 of Windows, ports 501, 502 and 503)')
        self.ports = [database.free_port() for _ in range(3)]
        self.assertEqual(self.until(self.server(b'\0'), 'nobody'),
                         'nobody had UDP port 503 of 127.0.0.1 of Windows, 2 s after its TCP '
                         'ports were there')

    def test_the_ports_here_answer_once_those_of_windows_are_there(self):
        server = self.server(b'\1')
        self.assertEqual(self.until(server, 'all'), 'all its ports were there')
        self.assertTrue(server.http3)
        for port in self.ports:
            socket.create_connection(('127.0.0.1', port), 5).close()

    def test_the_priority_is_normal_for_who_asks_for_it_alone_server_and_tool(self):
        self.assertFalse(beside.at_normal_priority)
        self.addCleanup(setattr, beside, 'at_normal_priority', False)
        for asked, says in ((False, '80'), (True, '80:normal')):
            beside.at_normal_priority = asked
            self.server(b'\1').kill()
            self.assertEqual(self.words[1:3], ['serve', '4' + says[2:]])
            self.program = 'pass'
            beside.run('load.exe', [], [4, 6], timeout=20)
            self.assertEqual(self.words[1:3], ['run', says])

    def test_what_the_tool_asks_here_again_finds_the_databases_of_this_run(self):
        self.program = 'pass'
        beside.run('load.exe', [], [4], timeout=20)
        self.assertEqual(self.passed_on, 'VTR_BENCH:VTR_DATABASES')
        self.program = STARTER % (None, None)
        beside.Server(['shop.exe'], self.ports, self.log, {'A': '1'}, [2]).kill()
        self.assertEqual(self.passed_on, 'A:VTR_BENCH:VTR_DATABASES')


class StarterTest(unittest.TestCase):
    def test_ours_is_made_anew_before_a_server_runs_from_its_folder(self):
        made = []
        self.addCleanup(setattr, beside, 'of_ours', beside.of_ours)
        beside.of_ours = lambda: made.append('ours') or 'ours'
        its = '/beside/publish/beside/release_win-x64/beside.exe'
        self.assertEqual(beside.starter('/temp/vtr-suite/one/tokio/shop.exe'),
                         '/temp/vtr-suite/one' + its)
        self.assertEqual(made, ['ours'])
        self.assertEqual(beside.starter('/tree/build/shop.exe'), 'ours')

    def test_a_port_of_a_server_is_none_that_windows_gives_to_a_connection(self):
        """Read from the source: only Windows runs it, and there the clash comes by chance."""
        with open(os.path.join(HERE, '../../servers/beside/Beside.cs'), encoding='utf-8') as f:
            source = f.read()
        drawn = re.findall(r'port = Random\.Shared\.Next\((\d+), (\d+)\);', source)
        self.assertEqual(len(drawn), 1, 'the range is not where this looks for it')
        first, end = map(int, drawn[0])
        self.assertGreater(first, 1023)
        self.assertGreater(end - first, 10_000)
        self.assertLessEqual(end, on_windows.FIRST)
        self.assertNotRegex(source, r'TcpListener\([^)]*, 0\)')  # 0: Windows chooses one of its own


if __name__ == '__main__':
    unittest.main()
