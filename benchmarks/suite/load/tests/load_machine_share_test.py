#!/usr/bin/env python3
"""--server-cpu of a server that is a machine without an operating system: it says itself how long
each of its cores computed (../machine_times.hpp). The machine is played here, by a server whose
process the load tool cannot see.

Usage: load_machine_share_test.py LOAD PLAIN_SERVER   (the second is not used)
"""
import contextlib
import http.server
import json
import os
import socket
import subprocess
import tempfile
import threading
import time
import unittest

from running import command, main

UNSEEN = ['unshare', '-Urp', '--fork', '--mount-proc']  # a tool that sees no process but its own
COST = 0.0005  # seconds of a core for each request


class Machine(http.server.ThreadingHTTPServer):
    """Two cores, to which the connections go in turn; each does one request at a time."""
    daemon_threads = True

    def __init__(self, says_cores=True, late=0):
        """`late`: for so many seconds a question for its counters stands in line."""
        super().__init__(('127.0.0.1', 0), Calls)
        self.says_cores, self.late = says_cores, late
        self.connections, self.requests, self.asked = 0, 0, 0
        self.cores = [threading.Lock(), threading.Lock()]
        self.busy = [0, 0]
        self.began = time.monotonic_ns()

    def counters(self):
        self.asked += 1
        time.sleep(self.late)
        elapsed = time.monotonic_ns() - self.began
        return {'postgres': {'open': None}, 'memcached': {'open': 0},
                'busy_ns': [[min(busy, elapsed), elapsed] for busy in self.busy]
                           if self.says_cores else []}


class Calls(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def setup(self):
        super().setup()
        self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.server.connections += 1
        self.core = self.server.connections % 2

    def log_message(self, *_):
        pass

    def do_GET(self):
        if self.path == '/counters':
            content = json.dumps(self.server.counters()).encode()
        else:
            content = b'Hello, World!'
            with self.server.cores[self.core]:
                begun = time.monotonic_ns()
                time.sleep(COST)
                self.server.busy[self.core] += time.monotonic_ns() - begun
                self.server.requests += 1
        self.send_response(200)
        self.send_header('Content-Length', str(len(content)))
        self.end_headers()
        self.wfile.write(content)


@contextlib.contextmanager
def machine(**how):
    with Machine(**how) as it:
        threading.Thread(target=it.serve_forever, daemon=True).start()
        try:
            yield it
        finally:
            it.shutdown()


def load(it, *args):
    """What the tool says, and its result file."""
    with tempfile.TemporaryDirectory() as folder:
        file = os.path.join(folder, 'result.json')
        done = subprocess.run(
            [*UNSEEN, *command(it.server_address[1], '--scenario=plaintext', '--connections=16',
                               '--result=' + file, *args)],
            capture_output=True, text=True, timeout=40, check=False)
        if not os.path.exists(file):
            return done, None
        with open(file, encoding='utf-8') as f:
            return done, json.load(f)


class MachineShare(unittest.TestCase):
    def test_the_rate_for_a_share_is_found_by_what_the_machine_says(self):
        with machine() as it:
            done, result = load(it, '--server-cpu=50')
            cost = sum(it.busy) / it.requests  # nanoseconds
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn('The server is the machine, and a share is of the 2 processors', done.stdout)
        self.assertIn('says itself how long each of its cores computed', done.stdout)
        self.assertEqual((result['server']['name'], result['server']['processors']),
                         ('the machine', 2))
        run, = result['loads'][0]['runs']
        self.assertAlmostEqual(run['server_share'], 0.5, delta=0.1)
        # The share is of both cores, and of the second for which it was looked at.
        self.assertAlmostEqual(run['server_share'], run['done_in_time'] * cost / 2e9, delta=0.05)
        self.assertGreaterEqual(run['server_busiest_thread'], run['server_share'])
        self.assertNotIn('server_memory', run)

    def test_a_full_machine_is_asked_so_early_that_it_answers_within_the_run(self):
        with machine(late=0.3) as it:
            done, result = load(it)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        # Asked at the end it would tell of 0.7 s with a load, and of 0.3 s without.
        self.assertGreater(result['loads'][0]['runs'][0]['server_share'], 0.8)
        self.assertEqual(it.asked, 3)  # whether it is one, and at both ends of the run

    def test_a_server_that_says_nothing_of_cores_is_no_machine(self):
        with machine(says_cores=False) as it:
            shares, _ = load(it, '--server-cpu=50')
            done, result = load(it)
        self.assertEqual(shares.returncode, 1, shares.stdout)
        self.assertIn('belongs to another user', shares.stderr)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertNotIn('server_share', result['loads'][0]['runs'][0])
        self.assertEqual(result['server']['name'], '')


if __name__ == '__main__':
    main()
