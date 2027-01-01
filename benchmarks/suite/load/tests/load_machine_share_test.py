#!/usr/bin/env python3
"""--server-cpu of a server that is a machine without an operating system: it says itself how long
each of its cores computed (../machine_times.hpp). The machine is played here, by a server whose
process the load tool cannot see. How the search goes on at a machine that is full, or waits, is for
load_shares_test, which needs no server.

The computer is shared: a case that fails while other programs have the processors is skipped, and
the test says so (running.judged).

Usage: load_machine_share_test.py LOAD PLAIN_SERVER   (the second is not used)
"""
import concurrent.futures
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

from running import CROWD, command, judged, main

UNSEEN = ['unshare', '-Urp', '--fork', '--mount-proc']  # a tool that sees no process but its own
COST = 0.001  # seconds of a core for each request
FULL = 0.97  # of its time that the first core of a full machine says it computed


class Machine(http.server.ThreadingHTTPServer):
    """Two cores, to which the connections go in turn; each does one request at a time."""
    daemon_threads = True
    request_queue_size = 64  # so many connections may come at once

    def __init__(self, says_cores=True, late=0, once=None, full=False, silent=0, wrong=0):
        """`late`: for so many seconds a question for its counters stands in line; with `once`,
        from 1 on, only that one. `full`: all requests go to the first core, each has it for 5 ms,
        and it says that it computed for FULL of the time. `silent`: every fourth connection after
        the first eight, up to this one, gets no answer. `wrong`: each so many-th request is
        answered with 500."""
        super().__init__(('127.0.0.1', 0), Calls)
        self.wrong, self.requests = wrong, 0
        self.silent, self.full = silent, full
        self.open, self.counts = 0, threading.Lock()
        self.says_cores, self.late, self.once = says_cores, late, once
        self.connections, self.asked = 0, 0
        self.cores = [threading.Lock(), threading.Lock()]
        self.busy = [0, 0]
        self.began = time.monotonic_ns()

    def counters(self):
        self.asked += 1
        if self.once in (None, self.asked):
            time.sleep(self.late)
        elapsed = time.monotonic_ns() - self.began
        busy = [round(elapsed * FULL), 0] if self.full else self.busy
        return {'postgres': {'open': None}, 'memcached': {'open': 0},
                'busy_ns': [[min(each, elapsed), elapsed] for each in busy]
                           if self.says_cores else [],
                **({'machine': {'frames_between_cores': 10 * self.asked, 'cores': [
                    {'connections': self.open, 'passes': 2 * self.asked, 'sleeps': 0,
                     'interrupts': 0, 'frames_received': 0, 'frames_sent': 0}] * 2}}
                   if self.says_cores else {})}


class Calls(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def setup(self):
        super().setup()
        self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.server.connections += 1
        self.core = 0 if self.server.full else self.server.connections % 2
        self.silent = (8 < self.server.connections <= self.server.silent and
                       self.server.connections % 4 == 0)
        with self.server.counts:
            self.server.open += 1

    def finish(self):
        with self.server.counts:
            self.server.open -= 1
        super().finish()

    def log_message(self, *_):
        pass

    def do_GET(self):
        status = 200
        if self.path == '/counters':
            content = json.dumps(self.server.counters()).encode()
        elif self.silent:
            time.sleep(60)
            return
        else:
            content = b'Hello, World!'
            with self.server.cores[self.core]:
                time.sleep(0.005 if self.server.full else COST)
                # That it took longer on a busy computer is no work of the machine's.
                self.server.busy[self.core] += round(COST * 1e9)
            with self.server.counts:
                self.server.requests += 1
                if self.server.wrong and self.server.requests % self.server.wrong == 0:
                    status = 500
        self.send_response(status)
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


def load(it, *args, keeps=True):
    """What the tool says, and its result file, if it `keeps` one."""
    with tempfile.TemporaryDirectory() as folder:
        file = os.path.join(folder, 'result.json')
        done = subprocess.run(
            [*UNSEEN, *command(it.server_address[1], '--scenario=plaintext', '--connections=16',
                               *(['--result=' + file] if keeps else []), *args)],
            capture_output=True, text=True, timeout=30, check=False)
        CROWD.words += [done.stdout, done.stderr]
        if not os.path.exists(file):
            return done, None
        with open(file, encoding='utf-8') as f:
            return done, json.load(f)


def worked(run, seconds=1):
    """The share of both cores that the requests of this run cost."""
    return run['done_in_time'] * COST / 2 / seconds


# The machines and their loads, all at the same time: they are waits for the most part.
MACHINES = {
    'a share': ({'late': 0.6, 'once': 3}, ['--server-cpu=25']),  # its first look is made again
    # So long that a busy computer's delay of the last answer is not too late: 240 ms may be.
    'full': ({'late': 0.6}, ['--seconds=6']),
    'late begin': ({'late': 0.6, 'once': 2}, []),
    'late end': ({'late': 0.6, 'once': 3}, []),
    'always late': ({'late': 0.6}, ['--server-cpu=50']),
    # Some connections are silent in its first look only, which is made again.
    'silent once': ({'full': True, 'silent': 16, 'late': 0.6, 'once': 3}, ['--server-cpu=75']),
    'wrong answers': ({'wrong': 100}, ['--server-cpu=25'], {'keeps': False}),
    'no cores': ({'says_cores': False}, []),
    'no cores, a share': ({'says_cores': False}, ['--server-cpu=50']),
}


class MachineShare(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        def one(case):
            how, words, *more = case
            with machine(**how) as it:
                try:
                    return *load(it, *words, **(more[0] if more else {})), it.asked
                except subprocess.TimeoutExpired as late:
                    return late
        CROWD.begin()
        with concurrent.futures.ThreadPoolExecutor(len(MACHINES)) as pool:
            cls.told = dict(zip(MACHINES, pool.map(one, MACHINES.values()), strict=True))

    def of(self, case):
        """What the tool said of this machine, its result file, and how often it was asked."""
        told = self.told[case]
        if isinstance(told, Exception):
            raise told
        return told

    @judged
    def test_the_rate_for_a_share_is_found_by_what_the_machine_says(self):
        done, result, _ = self.of('a share')
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn('The server is the machine, and a share is of the 2 processors', done.stdout)
        self.assertIn('says itself how long each of its cores computed', done.stdout)
        self.assertEqual((result['server']['name'], result['server']['processors']),
                         ('the machine', 2))
        run, = result['loads'][0]['runs']
        self.assertAlmostEqual(run['server_share'], 0.25, delta=0.05)
        # The share is of both cores, and of the second for which it was looked at.
        self.assertAlmostEqual(run['server_share'], worked(run), delta=0.05)
        self.assertGreaterEqual(run['server_busiest_thread'], run['server_share'])
        self.assertEqual(len(run['server_cores']), 2)
        self.assertEqual(max(run['server_cores']), run['server_busiest_thread'])
        self.assertAlmostEqual(sum(run['server_cores']) / 2, run['server_share'], places=6)
        self.assertNotIn('server_memory', run)
        # The two looks are one after the other, and the second is while the load's connections are
        # open, with the one that asks.
        self.assertAlmostEqual(run['server_did']['seconds'], 1, delta=0.2)
        self.assertEqual(run['server_did']['frames_between_cores'], 10)
        self.assertEqual([core['passes'] for core in run['server_did']['cores']], [2, 2])
        many = result['loads'][0]['asked']['connections']
        self.assertGreaterEqual(run['server_did']['cores'][0]['connections'], many)
        self.assertGreaterEqual(run['last_port'] - run['first_port'], many - 1)

    @judged
    def test_a_full_machine_is_asked_so_early_that_it_answers_within_the_run(self):
        done, result, asked = self.of('full')
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        run, = result['loads'][0]['runs']
        self.assertIn('server_share', run)  # asked at the end it would answer 0.6 s too late
        # The share is of the 4.8 s between the answers: 0.05 more than of all 6 on a busy computer.
        self.assertAlmostEqual(run['server_share'], worked(run, 6), delta=0.1)
        self.assertEqual(asked, 3)  # whether it is one, and at both ends of the run

    @judged
    def test_a_machine_that_tells_its_work_too_late_has_no_share_and_the_reason_is_told(self):
        for case in ('late begin', 'late end'):
            done, result, asked = self.of(case)
            self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
            self.assertEqual(asked, 3)
            self.assertNotIn('server_share', result['loads'][0]['runs'][0])
            self.assertIn('the server computed is not known: the machine tells it itself, and its '
                          'answers came too late for a run of 1 s.', done.stdout)
            self.assertNotIn('--server-pid', done.stdout)

    @judged
    def test_the_search_ends_with_the_reason_when_three_looks_were_told_of_too_late(self):
        done, _, asked = self.of('always late')
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertEqual(asked, 1 + 3 * 2)  # it is one; three looks
        self.assertIn('its answers came too late for a run of 1 s', done.stderr)

    @judged
    def test_silence_in_a_look_that_is_made_again_is_not_forgotten(self):
        done, result, _ = self.of('silent once')
        why = '2 of the 16 connections never had an answer in a look at it'
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertEqual(result['loads'][0]['missing'], why)
        self.assertIn('core 0 at 97.0 %', done.stderr)  # which would be a result without that
        self.assertIn('That says nothing sure: ' + why, done.stderr)

    @judged
    def test_wrong_answers_at_a_share_are_a_failure_without_a_result_file_too(self):
        done, result, _ = self.of('wrong answers')
        self.assertIsNone(result)
        self.assertRegex(done.stdout, r"server's CPU +\d")  # the share was found, and measured
        self.assertEqual(done.returncode, 1, done.stdout)

    @judged
    def test_a_server_that_says_nothing_of_cores_is_no_machine(self):
        shares, *_ = self.of('no cores, a share')
        done, result, _ = self.of('no cores')
        self.assertEqual(shares.returncode, 1, shares.stdout)
        self.assertIn('belongs to another user', shares.stderr)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertNotIn('server_share', result['loads'][0]['runs'][0])
        self.assertEqual(result['server']['name'], '')


if __name__ == '__main__':
    main()
