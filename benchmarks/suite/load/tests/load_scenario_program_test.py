#!/usr/bin/env python3
"""The load tool's --scenario against a small server of its own: whom it measures, and what it says
of the sessions that are used once.

Usage: load_scenario_program_test.py LOAD PLAIN_SERVER   (the second is not used)
"""
import contextlib
import http.server
import re
import socket
import subprocess
import sys
import threading
import unittest

from running import load, main, number


class Calls(http.server.BaseHTTPRequestHandler):
    """TechEmpower's /json, and the shop's sign-out, which takes any token once."""
    protocol_version = 'HTTP/1.1'
    used, twice = set(), 0

    def setup(self):
        super().setup()
        self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def log_message(self, *_):
        pass

    def answer(self, status, content=b''):
        self.send_response(status)
        if status != 204:
            self.send_header('Content-Length', str(len(content)))
        self.end_headers()
        self.wfile.write(content)

    def do_GET(self):
        self.answer(*((200, b'{"message":"Hello, World!"}') if self.path == '/json' else (404,)))

    def do_POST(self):
        token = self.headers['Authorization']
        if self.path != '/logout' or self.headers['Content-Length'] != '0' or not token:
            return self.answer(400)
        Calls.twice += token in self.used
        self.used.add(token)
        return self.answer(204)


def serve():
    with http.server.ThreadingHTTPServer(('127.0.0.1', 0), Calls) as server:
        server.daemon_threads = True
        threading.Thread(target=server.serve_forever, daemon=True).start()
        print(server.server_address[1], flush=True)
        sys.stdin.read()
        print(len(Calls.used), Calls.twice, flush=True)


@contextlib.contextmanager
def shop():
    """Its port; and behind it, once it has ended, the tokens that it saw and those seen twice."""
    with subprocess.Popen([sys.executable, __file__, 'serve'], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as running:
        told = [int(running.stdout.readline())]
        try:
            yield told
        finally:
            try:
                told += map(int, running.communicate(timeout=5)[0].split())
            finally:
                running.kill()


def scenario(told, name, *more, known=('--built-elsewhere',)):
    return load(told[0], '--scenario', name, '--connections=2', *known, *more)


class Scenario(unittest.TestCase):
    def test_a_server_of_unknown_sources_is_refused_unless_a_person_says_so(self):
        with shop() as told:
            done = scenario(told, 'json', known=())
            self.assertEqual(done.returncode, 2, done.stdout)
            self.assertRegex(done.stderr, r'^load: nothing says from which sources /\S+ was built, '
                             r'as benchmarks/suite/servers/build.py notes it\. With '
                             r'--built-elsewhere it is measured all the same\n$')
            page = load(told[0])  # a page is anybody's
            self.assertNotIn('nothing says', page.stderr)
            done = scenario(told, 'json')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn('/, the scenario json\n', done.stdout)
        self.assertGreater(number(done.stdout, 'requests a second'), 50)
        self.assertNotIn('--cold-from', done.stdout)

    def test_sessions_go_on_where_the_last_run_ended(self):
        with shop() as told:
            done = scenario(told, 'logout')
            self.assertEqual(done.returncode, 0, done.stderr)
            after = int(re.search(r'\nFor the next run on this database: --cold-from (\d+)\n$',
                                  done.stdout).group(1))
            again = scenario(told, 'logout', '--cold-from=%d' % after)
            self.assertEqual(again.returncode, 0, again.stderr)
            last = int(re.search(r'--cold-from (\d+)\n$', again.stdout).group(1))
        self.assertGreater(last, after)
        _, tokens, twice = told
        self.assertEqual(twice, 0)
        self.assertLessEqual(last - 1 - tokens, 2)  # one on each connection may not have gone out
        self.assertGreaterEqual(last - 1, tokens)

    def test_a_run_that_uses_them_up_tells_no_numbers(self):
        with shop() as told:
            done = scenario(told, 'logout', '--cold-from=199990')
        self.assertEqual(done.returncode, 1)
        self.assertIn('sessions that no cache has were used up', done.stderr)
        self.assertIn('leave --cold-from out', done.stderr)
        self.assertNotIn('requests a second', done.stdout)
        self.assertTrue(done.stdout.endswith("The next run needs a new database: this one's "
                                             'sessions are used up.\n'), done.stdout)

    def test_a_rate_that_needs_more_than_there_are_is_refused_before_it_begins(self):
        with shop() as told:
            done = scenario(told, 'logout', '--cold-from=199000', '--rate=1002')
            self.assertEqual(done.returncode, 2)
            self.assertIn('these runs need 1,002 sessions of the shop that no cache has, and from '
                          '--cold-from 199000 on there are 1,001.', done.stderr)
        self.assertEqual(told[1:], [0, 0])
        # Of a mix 5 in 100 requests need one, and it goes on to the first look.
        with shop() as told:
            done = scenario(told, 'browse', '--cold-from=199000', '--rate=1002')
        self.assertEqual(done.returncode, 1)
        self.assertIn('with status 404, not 200', done.stderr)


if __name__ == '__main__':
    if sys.argv[1:] == ['serve']:
        serve()
    else:
        main()
