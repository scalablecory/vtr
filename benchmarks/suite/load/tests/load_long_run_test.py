#!/usr/bin/env python3
"""Runs of the load tool that are long enough to have a course: its table and its file, and what is
left of them when the server or the person ends one before its time. How a course is judged is in
load_course_test and load_trend_test.

Usage: load_long_run_test.py LOAD PLAIN_SERVER
"""
import json
import os
import signal
import subprocess
import tempfile
import time
import unittest

from running import command, found, main, server


class LongRun(unittest.TestCase):
    def broken_off(self, args, end, ctrl_c=signal.default_int_handler):
        """Of a tool on a server with these arguments: its code, its words, what it complains of and
        the load of its file. `end` gets the tool and the server's process. `ctrl_c` is SIG_IGN for
        a tool that is started deaf to it."""
        with tempfile.TemporaryDirectory() as folder, server(5000) as (port, worker):
            name = os.path.join(folder, 'one.json')
            # A shell starts what runs behind it deaf to Ctrl+C, and a child is what its parent is.
            ours = signal.signal(signal.SIGINT, ctrl_c)
            try:
                running = subprocess.Popen(  # pylint: disable=consider-using-with
                    command(port, *args, '--result', name), stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE, text=True)
            finally:
                signal.signal(signal.SIGINT, ours)
            with running:
                try:
                    said = end(running, worker)
                    begun = time.monotonic()
                    out, wrong = running.communicate(timeout=20)
                finally:
                    running.kill()
            self.assertLess(time.monotonic() - begun, 10)
            with open(name, encoding='utf-8') as f:
                (one,) = json.load(f)['loads']
        return running.returncode, said + out, wrong, one

    def test_a_server_that_ends_leaves_the_runs_before_and_the_course_until_then(self):
        def end(running, worker):
            said = ''
            while 'run 1 of 3' not in said:
                line = running.stdout.readline()
                self.assertTrue(line, said)
                said += line
            time.sleep(5)
            os.kill(worker, signal.SIGKILL)
            return said

        code, out, wrong, one = self.broken_off(
            ['--connections=8', '--seconds=20', '--runs=3'], end)
        self.assertEqual(code, 1, out + wrong)
        why = r'the server ended between [2-6] and [3-7] s of the run\. Its memory went from ' \
              r'[0-9.]+ [KM]B to [0-9.]+ [KM]B '
        self.assertRegex(wrong, '^load: ' + why)
        self.assertRegex(one['ended'], '^' + why)
        self.assertTrue(one['failed'])
        self.assertIn('a run ended before its time: ' + one['ended'], one['doubts'])

        # The first run is whole.
        found(r'^1 run of 20 s ', out)
        found(r'^over the run +a second +P50 +P99 +CPUs +memory +files +threads$', out)
        last = found(r'^ +to 20 s +[0-9,]+ +[0-9.]+ ms +[0-9.]+ ms +\d\.\d\d +([0-9.]+) [KM]B +'
                     r'(\d+) +(\d+)$', out)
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

        # Of the second there is what it was before the server ended.
        found(r'^Run 2 ended before its time, and is not in the numbers above\. Until then:$', out)
        self.assertIn(out.count('\nover the run '), (2,))
        self.assertIn(len(one['until_then']), range(2, 7))
        for each in one['until_then']:
            self.assertGreater(each['done'], 100)
            self.assertGreater(each['server_memory'], 10_000)

    def test_a_person_who_ends_a_run_has_what_there_was(self):
        def end(running, _):
            time.sleep(4)
            running.send_signal(signal.SIGINT)
            return ''

        code, out, wrong, one = self.broken_off(['--connections=4', '--seconds=57'], end)
        self.assertEqual(code, 1, out + wrong)
        why = r'you ended the run after [2-5] s that were looked at'
        self.assertRegex(wrong, '^load: %s$' % why)
        found(r'^Run 1 ended before its time\. Until then:$', out)
        self.assertNotIn('latency', out)
        self.assertRegex(one['missing'], '^%s$' % why)
        self.assertEqual(one['runs'], [])
        self.assertIn(len(one['until_then']), range(1, 5))

    def test_a_tool_that_was_started_deaf_to_ctrl_c_goes_on(self):
        def end(running, worker):
            time.sleep(3)
            running.send_signal(signal.SIGINT)
            time.sleep(1.5)
            os.kill(worker, signal.SIGKILL)
            return ''

        code, out, wrong, _ = self.broken_off(['--connections=4', '--seconds=57'], end,
                                              signal.SIG_IGN)
        self.assertEqual(code, 1, out + wrong)
        self.assertIn('the server ended between ', wrong)
        self.assertNotIn('you ended', wrong)


if __name__ == '__main__':
    main()
