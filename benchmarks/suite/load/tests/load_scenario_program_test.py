#!/usr/bin/env python3
"""The load tool's --scenario against a small server of its own: whom it measures, that a session
which is used once is used once, and that the databases have the work.

Usage: load_scenario_program_test.py LOAD PLAIN_SERVER   (the second is not used)
"""
import concurrent.futures
import contextlib
import http.server
import json
import os
import signal
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
import unittest

import little_databases
from running import PROGRAMS, load, main, number


class Calls(http.server.BaseHTTPRequestHandler):
    """TechEmpower's /json, and the shop's sign-out, which takes any token once."""
    protocol_version = 'HTTP/1.1'
    used, twice, requests = set(), 0, 0
    # 'idle': a sign-out does nothing; 'idle once': in the first run; 'warm': the cache had each
    # session; 'own': nobody asks it
    how = ''
    idle, asked = 0, 0  # sign-outs that did nothing, and how often the two databases were asked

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
        Calls.requests += 1
        Calls.twice += token in self.used
        self.used.add(token)
        return self.answer(204)

    @classmethod
    def counts(cls):
        used = len(cls.used)
        cls.asked += 1
        # The load tool asks both three times until the first run is over, the first time for the
        # file's name; and this is PostgreSQL's third.
        if cls.how == 'idle once' and cls.asked <= 5:
            cls.idle = used
        if cls.how == 'idle':
            cls.idle = used
        return {'orders': 200_000, 'lines': 600_000, 'sold': 0, 'taken': 0, 'bad_totals': 0,
                'bad_prices': 0, 'customers': 0,
                'sessions': 210_000 - used + cls.idle,
                'asked': 0 if cls.how == 'own' else used,
                'stored': 0 if cls.how == 'warm' else used}


def serve(how):
    Calls.how = how
    # Python's 5 are full on a busy computer, and the system says so to nobody: who knocks then
    # knocks again after 1 s, 3 s and 7 s.
    socketserver.TCPServer.request_queue_size = 128
    with (http.server.ThreadingHTTPServer(('127.0.0.1', 0), Calls) as server,
          little_databases.answering(Calls.counts) as databases):
        server.daemon_threads = True
        for each in (server, databases):
            threading.Thread(target=each.serve_forever, daemon=True).start()
        print(server.server_address[1], databases.server_address[1], flush=True)
        sys.stdin.read()
        print(len(Calls.used), Calls.twice, Calls.requests, flush=True)


class Shop:
    """The server and its databases, for a `with`. Then: the `tokens` that it saw, how many came
    `twice`, and the `requests`."""
    def __init__(self, how='', **cold):
        self.how, self.cold = how, cold

    def __enter__(self):
        self.running = subprocess.Popen([sys.executable, __file__, 'serve', self.how],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.port, databases = map(int, self.running.stdout.readline().split())
        self.folder = tempfile.TemporaryDirectory()
        little_databases.make(self.folder.name, databases, **self.cold)
        self.before = os.environ.get('VTR_BENCH')
        os.environ['VTR_BENCH'] = self.folder.name
        return self

    def next_cold(self):
        return little_databases.next_cold(self.folder.name)

    def __exit__(self, *_):
        if self.before is None:
            del os.environ['VTR_BENCH']
        else:
            os.environ['VTR_BENCH'] = self.before
        self.folder.cleanup()
        with self.running:
            try:
                out = self.running.communicate(timeout=5)[0]
            finally:
                self.running.kill()
        self.tokens, self.twice, self.requests = map(int, out.split())

    def load(self, name, *more, known=('--built-elsewhere',)):
        return load(self.port, '--scenario', name, '--connections=2', *known, *more)


class Scenario(unittest.TestCase):
    def test_a_server_of_unknown_sources_is_refused_unless_a_person_says_so(self):
        with Shop() as shop:
            done = shop.load('json', known=())
            self.assertEqual(done.returncode, 2, done.stdout)
            self.assertRegex(done.stderr, r'^load: nothing says from which sources /\S+ was built, '
                             r'as benchmarks/suite/servers/build.py notes it\. With '
                             r'--built-elsewhere it is measured all the same\n$')
            page = load(shop.port, '--connections=2')  # a page is anybody's
            self.assertEqual(page.returncode, 0, page.stderr)
            self.assertNotIn('nothing says', page.stderr)
            done = shop.load('json')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn('/, the scenario json\n', done.stdout)
        self.assertGreater(number(done.stdout, 'requests a second'), 50)
        self.assertNotIn('memcached', done.stdout)

    def test_the_shop_without_its_databases_is_not_measured(self):
        with Shop() as shop:
            os.unlink(os.path.join(shop.folder.name, 'run/ports'))
            done = shop.load('logout')
        self.assertEqual(done.returncode, 1)
        self.assertEqual(done.stderr, "load: the shop's databases do not run: benchmarks/suite/"
                         'database.py starts them\n')
        self.assertEqual(shop.requests, 0)

    def test_each_run_goes_on_where_the_last_one_ended(self):
        with Shop() as shop:
            done = shop.load('logout', '--runs=2')
            self.assertEqual(done.returncode, 0, done.stderr + done.stdout)
            self.assertRegex(done.stdout, r'\nThe server put [\d,]+ sessions into memcached, and '
                             r'[\d,]+ were new to it\.\n')
            after = shop.next_cold()
            again = shop.load('logout')
            self.assertEqual(again.returncode, 0, again.stderr + again.stdout)
            last = shop.next_cold()
        self.assertGreater(after, 100)
        self.assertGreater(last, after)
        self.assertEqual(shop.twice, 0)
        # One on each connection of the three runs may not have gone out.
        self.assertLessEqual(last - 1 - shop.tokens, 6)
        self.assertGreaterEqual(last - 1, shop.tokens)

    def test_two_at_once_take_different_sessions(self):
        with Shop() as shop, concurrent.futures.ThreadPoolExecutor(2) as both:
            for done in [both.submit(shop.load, 'logout') for _ in range(2)]:
                self.assertIn('requests a second', done.result().stdout)
        self.assertGreater(shop.requests, 100)
        self.assertEqual(shop.twice, 0)

    def test_a_run_that_is_broken_off_leaves_what_it_used_behind(self):
        with Shop() as shop:
            words = [PROGRAMS['load'], 'http://127.0.0.1:%d/' % shop.port, '--scenario=logout',
                     '--connections=2', '--built-elsewhere', '--threads=1', '--seconds=30']
            with subprocess.Popen(words, stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL) as running:
                end = time.monotonic() + 20
                while shop.next_cold() < 50 and time.monotonic() < end:
                    time.sleep(0.02)
                running.send_signal(signal.SIGINT)
                with contextlib.suppress(subprocess.TimeoutExpired):
                    running.wait(5)
                running.kill()
            used = shop.next_cold()
            self.assertGreaterEqual(used, 50)
            self.assertEqual(shop.load('logout').returncode, 0)
        self.assertEqual(shop.twice, 0)

    def test_a_server_that_does_nothing_has_failed(self):
        with Shop('idle') as shop:
            done = shop.load('logout')
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertRegex(done.stdout, '\nTHE DATABASE DOES NOT HAVE THIS WORK, so these numbers '
                         "are not the shop's:\n  it has 0 sessions more than before, and by the "
                         r'answers it has to have at most -[1-9]')
        self.assertIn('requests a second', done.stdout)

    def test_a_cache_that_had_the_sessions_is_a_doubt(self):
        with Shop('warm') as shop:
            done = shop.load('logout')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn(' were new to it. They had been used before, or the server ', done.stdout)

    def test_a_cache_that_is_not_asked_is_a_doubt(self):
        with Shop('own') as shop:
            name = os.path.join(shop.folder.name, 'result')
            done = shop.load('logout', '--result', name)
            with open(name, encoding='utf-8') as f:
                result = json.load(f)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertTrue(result['loads'][0]['failed'])
        its = result['shop']
        self.assertRegex(its.pop('data'), '^[0-9a-f]{12}$')
        self.assertEqual(its, {'contract': '1', 'began': '2027-01-05T10:20:30.000000Z',
                               # The stand-in is one program with this test's server.
                               'runs_on': result['server']['runs_on'],
                               'postgres': '16.4 (Little)', 'memcached': '1.6.24',
                               'bytes': 40_000_000, 'new_orders': 0, 'cold_used': 0,
                               'cold': 200_000})
        run = result['loads'][0]['runs'][0]
        self.assertGreater(run['databases_share'], 0)
        # One program, looked at a moment later: its thread is as busy as that of the server.
        self.assertGreater(run['server_busiest_thread'], 0.01)
        self.assertAlmostEqual(run['databases_busiest_thread'] / run['server_busiest_thread'], 1,
                               delta=0.3)
        self.assertIn('It was asked for 0 sessions, and ', done.stdout)
        self.assertIn('the server looks for them elsewhere', done.stdout)

    def test_a_bad_run_is_not_the_fault_of_the_next(self):
        with Shop('idle once') as shop:
            done = shop.load('logout', '--runs=2')
        self.assertEqual(done.returncode, 1)
        self.assertIn('\n  after run 1: it has 0 sessions more', done.stdout)
        self.assertNotIn('after run 2', done.stdout)

    def test_a_run_that_uses_them_up_tells_no_numbers(self):
        with Shop(following=199_990) as shop:
            done = shop.load('logout')
            self.assertGreater(shop.next_cold(), 200_000)
            again = shop.load('logout')
        self.assertEqual(done.returncode, 1)
        self.assertIn("the shop's 200,000 sessions that no cache has were used up", done.stderr)
        self.assertIn('database.py --sessions 1000000\n', done.stderr)
        self.assertNotIn('requests a second', done.stdout)
        self.assertEqual((again.returncode, again.stdout), (2, ''))
        self.assertIn('of 200,000 there are 0 left', again.stderr)

    def test_a_rate_that_needs_more_than_there_are_is_refused_before_it_begins(self):
        with Shop(following=199_000) as shop:
            done = shop.load('logout', '--rate=1002')
        self.assertEqual((done.returncode, done.stdout), (2, ''))
        self.assertIn('this needs 1,002 sessions of the shop that no cache has, and of 200,000 '
                      'there are 1,001 left.', done.stderr)
        self.assertEqual(shop.requests, 0)
        # The settling of each run needs them as well, and for a sign-out the warm-up.
        with Shop(following=196_000) as shop:
            done = shop.load('logout', '--rate=1000', '--warm-up=2')
        self.assertIn('this needs 5,000 sessions', done.stderr)
        # Of a mix 5 in 100 requests need one, and it goes on to the first look.
        with Shop(following=199_000) as shop:
            done = shop.load('browse', '--rate=1002')
        self.assertEqual(done.returncode, 1)
        self.assertIn('with status 404, not 200', done.stderr)


if __name__ == '__main__':
    if sys.argv[1:2] == ['serve']:
        serve(sys.argv[2])
    else:
        main()
