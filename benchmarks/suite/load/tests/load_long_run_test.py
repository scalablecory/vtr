#!/usr/bin/env python3
"""A run of the load tool that is long enough to have a course: its table and its file, what it says
of a server that keeps a little of each request, and of one that ends before the run does. How a
course is judged is in load_course_test.

Usage: load_long_run_test.py LOAD PLAIN_SERVER
"""
import json
import os
import signal
import subprocess
import tempfile
import time
import unittest

from running import command, found, load, main, server


class LongRun(unittest.TestCase):
    def test_the_course_is_in_the_report_and_in_the_file(self):
        with tempfile.TemporaryDirectory() as folder, server(5000) as (port, _):
            name = os.path.join(folder, 'one.json')
            done = load(port, '--connections=8', '--seconds=20', '--result', name)
            with open(name, encoding='utf-8') as f:
                (one,) = json.load(f)['loads']
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        found(r'^over the run +a second +P50 +P99 +CPUs +memory +files +threads$', done.stdout)
        last = found(r'^ +to 20 s +[0-9,]+ +[0-9.]+ ms +[0-9.]+ ms +\d\.\d\d +([0-9.]+) [KM]B +'
                     r'(\d+) +(\d+)$', done.stdout)
        self.assertGreater(int(last[2]), 8)
        (run,) = one['runs']
        self.assertEqual(len(run['course']), 20)
        self.assertLessEqual(abs(sum(each['done'] for each in run['course'])
                                 - run['done_in_time']), 8)
        for each in run['course']:
            self.assertGreaterEqual(each['p50_ns'], 5e6)
            self.assertGreater(each['server_memory'], 10_000)
            self.assertIsNone(each.get('databases_memory'))
        self.assertEqual(run['course'][-1]['server_files'], int(last[2]))

    def test_a_server_that_ends_is_told_at_once_and_has_no_numbers(self):
        with server(5000) as (port, worker), subprocess.Popen(
                command(port, '--connections=4', '--seconds=60'), stdout=subprocess.PIPE,
                stderr=subprocess.PIPE, text=True) as running:
            try:
                time.sleep(4)
                begun = time.monotonic()
                os.kill(worker, signal.SIGKILL)
                out, wrong = running.communicate(timeout=20)
            finally:
                running.kill()
        self.assertLess(time.monotonic() - begun, 10)
        self.assertEqual(running.returncode, 1, out + wrong)
        self.assertRegex(wrong, r'^load: the server ended [2-6] s into the run, so there are no '
                                r'numbers\. Its memory went from [0-9.]+ [KM]B to [0-9.]+ [KM]B ')
        self.assertNotIn('latency', out)


if __name__ == '__main__':
    main()
