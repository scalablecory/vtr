#!/usr/bin/env python3
"""--server-cpu of a server that is a machine without an operating system: it says itself how long
each of its cores computed (../machine_times.hpp). The machine is played here, by a server whose
process the load tool cannot see.

Usage: load_machine_share_test.py LOAD PLAIN_SERVER   (the second is not used)
"""
import concurrent.futures
import contextlib
import http.server
import json
import os
import re
import socket
import subprocess
import tempfile
import threading
import time
import unittest

from running import command, main

UNSEEN = ['unshare', '-Urp', '--fork', '--mount-proc']  # a tool that sees no process but its own
COST = 0.0005  # seconds of a core for each request
LONGER = 'Before anybody says what stops it, it is looked at for'


class Machine(http.server.ThreadingHTTPServer):
    """Two cores, to which the connections go in turn; each does one request at a time."""
    daemon_threads = True
    request_queue_size = 512  # so many connections come at once

    def __init__(self, says_cores=True, late=0, once=None, waits=0, until=None, holds=0,
                 late_from=1, silent=0, dear=False, wrong=0):
        """`late`: for so many seconds a question for its counters stands in line; with `once`,
        from 1 on, only that one. `waits`: so many seconds each request takes of a database that
        does two at a time, and three times as many with more than 20 connections; with `until`
        only before that question. `holds`: all requests go to the first core, and each has it for
        so many seconds. `late_from`: no question before that one is late. `silent`: every fourth
        connection after the first eight, up to this one, gets no answer. `dear`: with more than
        300 connections a request costs six times as much. `wrong`: each so many-th request is
        answered with 500."""
        super().__init__(('127.0.0.1', 0), Calls)
        self.wrong, self.requests = wrong, 0
        self.late_from, self.silent, self.dear = late_from, silent, dear
        self.waits, self.until, self.database = waits, until, threading.Semaphore(2)
        self.holds, self.open, self.counts = holds, 0, threading.Lock()
        self.says_cores, self.late, self.once = says_cores, late, once
        self.connections, self.asked = 0, 0
        self.cores = [threading.Lock(), threading.Lock()]
        self.busy = [0, 0]
        self.began = time.monotonic_ns()

    def counters(self):
        self.asked += 1
        if self.once in (None, self.asked) and self.asked >= self.late_from:
            time.sleep(self.late)
        elapsed = time.monotonic_ns() - self.began
        return {'postgres': {'open': None}, 'memcached': {'open': 0},
                'busy_ns': [[min(busy, elapsed), elapsed] for busy in self.busy]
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
        self.core = 0 if self.server.holds else self.server.connections % 2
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
            content = (b'Hello, World!' if self.path == '/plaintext' else
                       b'[{"id":1,"randomNumber":1}]')
            if self.server.waits and (not self.server.until or
                                      self.server.asked < self.server.until):
                with self.server.database:
                    time.sleep(self.server.waits * (3 if self.server.open > 20 else 1))
            with self.server.cores[self.core]:
                begun = time.monotonic_ns()
                time.sleep(self.server.holds or COST)
                # Longer on a busy computer, which is no work of the machine's, but for a full one.
                self.server.busy[self.core] += (time.monotonic_ns() - begun if self.server.holds
                                                else round(COST * 1e9) * (
                                                    6 if self.server.dear and
                                                    self.server.open > 300 else 1))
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


def load(it, *args, asks=('--scenario=plaintext',), keeps=True):
    """What the tool says, and its result file, if it `keeps` one."""
    with tempfile.TemporaryDirectory() as folder:
        file = os.path.join(folder, 'result.json')
        done = subprocess.run(
            [*UNSEEN, *command(it.server_address[1], *asks, '--connections=16',
                               *(['--result=' + file] if keeps else []), *args)],
            capture_output=True, text=True, timeout=40, check=False)
        if not os.path.exists(file):
            return done, None
        with open(file, encoding='utf-8') as f:
            return done, json.load(f)


def worked(run, seconds=1):
    """The share of both cores that the requests of this run cost."""
    return run['done_in_time'] * COST / 2 / seconds


# The machines and their loads, of which none depends on how fast this computer is.
BESIDE = {
    'a share': ({'late': 0.6, 'once': 3}, ['--server-cpu=25']),  # its first look is made again
    # So long that a busy computer's delay of the last answer is not too late: 240 ms may be.
    'full': ({'late': 0.6}, ['--seconds=6']),
    'late begin': ({'late': 0.6, 'once': 2}, []),
    'late end': ({'late': 0.6, 'once': 3}, []),
    'always late': ({'late': 0.6}, ['--server-cpu=50']),
    'waits': ({'waits': 0.005}, ['--server-cpu=50'],  # 400 a second are a tenth of both cores
              {'asks': ('--scenario=cached-queries', '--count=1')}),
    # Two looks with 16 connections, and one with 64, 256 and 512 each, are eleven questions.
    'waits at first': ({'waits': 0.005, 'until': 12}, ['--server-cpu=25']),
    'one core full': ({'holds': 0.005}, ['--server-cpu=75']),
    # The same, and silent from its longer look on.
    'falls silent': ({'holds': 0.005, 'late': 5, 'late_from': 6}, ['--server-cpu=75']),
    'silent connections': ({'holds': 0.005, 'silent': 10 ** 6}, ['--server-cpu=75']),
    # A fifth of both cores with 512 connections, and a tenth in the longer look with 16.
    'dear': ({'waits': 0.005, 'dear': True}, ['--server-cpu=50']),
    'no cores': ({'says_cores': False}, []),
    'no cores, a share': ({'says_cores': False}, ['--server-cpu=50']),
}
# After those: this one process plays all machines, and with more at once a full core gets less than
# its time.
AFTER = {
    # Some connections are silent in its first look only, which is made again.
    'silent once': ({'holds': 0.005, 'silent': 16, 'late': 0.6, 'once': 3}, ['--server-cpu=75']),
    'wrong answers': ({'wrong': 100}, ['--server-cpu=25'], {'keeps': False}),
}


class MachineShare(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        """Many at the same time: they are waits for the most part."""
        def one(case):
            how, words, *more = case
            with machine(**how) as it:
                return *load(it, *words, **(more[0] if more else {})), it.asked
        with concurrent.futures.ThreadPoolExecutor(len(BESIDE)) as pool:
            cls.told = dict(zip(BESIDE, pool.map(one, BESIDE.values()), strict=True))
            cls.told.update(zip(AFTER, pool.map(one, AFTER.values()), strict=True))

    def test_the_rate_for_a_share_is_found_by_what_the_machine_says(self):
        done, result, _ = self.told['a share']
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

    def test_a_full_machine_is_asked_so_early_that_it_answers_within_the_run(self):
        done, result, asked = self.told['full']
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        run, = result['loads'][0]['runs']
        self.assertIn('server_share', run)  # asked at the end it would answer 0.6 s too late
        # The share is of the 4.8 s between the answers: 0.05 more than of all 6 on a busy computer.
        self.assertAlmostEqual(run['server_share'], worked(run, 6), delta=0.1)
        self.assertEqual(asked, 3)  # whether it is one, and at both ends of the run

    def test_a_machine_that_tells_its_work_too_late_has_no_share_and_the_reason_is_told(self):
        for case in ('late begin', 'late end'):
            done, result, asked = self.told[case]
            self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
            self.assertEqual(asked, 3)
            self.assertNotIn('server_share', result['loads'][0]['runs'][0])
            self.assertIn('the server computed is not known: the machine tells it itself, and its '
                          'answers came too late for a run of 1 s.', done.stdout)
            self.assertNotIn('--server-pid', done.stdout)

    def test_the_search_ends_with_the_reason_when_three_looks_were_told_of_too_late(self):
        done, _, asked = self.told['always late']
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertEqual(asked, 1 + 3 * 2)  # it is one; three looks
        self.assertIn('its answers came too late for a run of 1 s', done.stderr)

    def test_a_machine_that_waits_for_its_database_is_not_called_full(self):
        """With any number of connections its requests queue, as those of a full one do. Nor is it
        said that nobody was full, though all else is as that asks: nobody tells here how busy the
        way to the machine was."""
        done, result, asked = self.told['waits']
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertRegex(result['loads'][0]['missing'],
                         r'^at most \d+\.\d % of 2 processors, core [01] at \d+\.\d %, the load '
                         r'tool at \d+\.\d %, with up to 512 connections: it waited for something '
                         r'else$')
        # The last look is with the number that gave the most requests, not with the last one tried.
        self.assertEqual(done.stdout.count(LONGER), 1, done.stdout)
        self.assertIn(LONGER + ' 4 s, with 16 connections.\n', done.stdout)
        self.assertEqual(asked, 1 + 6 * 2)

    def test_the_longer_look_judges_a_machine_that_seemed_to_wait(self):
        done, result, _ = self.told['waits at first']
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertEqual(done.stdout.count(LONGER), 1, done.stdout)
        run, = result['loads'][0]['runs']
        self.assertAlmostEqual(run['server_share'], 0.25, delta=0.05)

    def test_a_machine_with_a_full_core_is_looked_at_for_longer_before_that_is_said(self):
        done, result, asked = self.told['one core full']
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertEqual(done.stdout.count(LONGER), 1, done.stdout)
        self.assertEqual(asked, 1 + 3 * 2)
        told = re.fullmatch(r'not reached: at most (\d+)\.\d % of 2 processors, core 0 full at '
                            r'(\d+)\.\d %, the load tool at \d+\.\d %, (\d+) requests a second',
                            result['loads'][0]['missing'])
        self.assertTrue(told, result['loads'][0]['missing'])
        share, core, rate = map(int, told.groups())
        self.assertTrue(45 <= share <= 50 and core >= 90, told[0])
        self.assertTrue(100 <= rate <= 200, told[0])  # 5 ms each, of one second and not of four

    def test_a_full_core_is_no_result_when_a_look_cannot_be_believed(self):
        for case, why in (('falls silent', r'the machine tells it itself, and its answers came too '
                           r'late for a run of 4 s\..*'),
                          ('silent connections', r'[2-4] of the 16 connections never had an '
                           r'answer in a look at it'),
                          ('silent once', r'2 of the 16 connections never had an answer in a look '
                           r'at it')):
            done, result, _ = self.told[case]
            self.assertEqual(done.returncode, 1, done.stdout)
            self.assertRegex(result['loads'][0]['missing'], '^' + why + '$')
            self.assertRegex(done.stderr, 'That says nothing sure: ' + why)

    def test_wrong_answers_at_a_share_are_a_failure_without_a_result_file_too(self):
        done, result, _ = self.told['wrong answers']
        self.assertIsNone(result)
        self.assertRegex(done.stdout, r"server's CPU +\d")  # the share was found, and measured
        self.assertEqual(done.returncode, 1, done.stdout)

    def test_the_most_that_it_used_is_told_also_when_the_longer_look_had_less(self):
        done, result, _ = self.told['dear']
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertIn(LONGER + ' 4 s, with 16 connections.\n', done.stdout)
        told = re.match(r'at most (\d+)\.\d % of 2 processors, core [01] at (\d+)\.\d %',
                        result['loads'][0]['missing'])
        self.assertTrue(told, result['loads'][0]['missing'])
        self.assertTrue(int(told[1]) >= 15 > int(told[2]), told[0])

    def test_a_server_that_says_nothing_of_cores_is_no_machine(self):
        shares, *_ = self.told['no cores, a share']
        done, result, _ = self.told['no cores']
        self.assertEqual(shares.returncode, 1, shares.stdout)
        self.assertIn('belongs to another user', shares.stderr)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertNotIn('server_share', result['loads'][0]['runs'][0])
        self.assertEqual(result['server']['name'], '')


if __name__ == '__main__':
    main()
