#!/usr/bin/env python3
"""Why the load tool has no rate for a share of the server's processors, or no share at all, against
plain_server.cpp: what it says of the server is true of the server.

Usage: load_no_share_test.py LOAD PLAIN_SERVER
"""
import contextlib
import os
import re
import signal
import subprocess
import unittest

from running import command, found, greedy_on, load, main, on_processors, server


class NoShare(unittest.TestCase):
    def test_a_process_apart_that_answers_has_to_be_named(self):
        with server(0, -1, 0, 0, 'apart') as (port, worker):
            hidden = load(port, '--connections=16', '--server-cpu=50')
            plain = load(port, '--connections=16')
            named = load(port, '--connections=16', '--server-pid=%d' % worker)
        self.assertEqual(hidden.returncode, 1, hidden.stdout)
        self.assertIn('so another process does its work. Name that one with --server-pid',
                      hidden.stderr)
        self.assertEqual(plain.returncode, 0, plain.stderr)
        self.assertIn('How much the server computed is not known: ', plain.stdout)
        self.assertNotIn("server's CPU  ", plain.stdout)
        self.assertRegex(named.stdout, r"\nserver's CPU +\d+\.\d %\n")

    def test_a_share_that_the_server_does_not_get_to(self):
        with server(300_000) as (port, _):
            # It waits, and computes next to nothing, however many ask it.
            done = load(port, '--connections=32', '--server-cpu=50,60', '--server-processors=1')
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertRegex(done.stderr, r'^load: the server does not stay at 50 %\. The most was '
                                      r'\d+\.\d % of 1 processor\. With up to 512 connections it '
                                      r'waited for something else')
        self.assertNotIn('latency', done.stdout)
        rows = re.findall(r'\n +\d0 % +- +at most \d+\.\d % of 1 processor, with up to 512 '
                          r'connections: it waited', done.stdout)
        self.assertEqual(len(rows), 2, done.stdout)
        # The second share does not try them all again.
        self.assertEqual(re.findall(r'\n  The server waited\. With (\d+) conn', done.stdout),
                         ['128', '512'], done.stdout)

    def test_a_server_whose_processor_is_taken_by_another_program(self):
        # Both on one processor: the server gets half of it, and stands in line as long.
        one = min(os.sched_getaffinity(0))
        with server(0, -1, 0, 400) as (port, worker):
            os.sched_setaffinity(worker, {one})
            with greedy_on(one):
                done = load(port, '--connections=8', '--server-cpu=90')
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertRegex(done.stderr, r'The most was \d+\.\d % of 1 processor\. Its threads stood '
                                      r'in line for a processor for [2-9]\d\.\d % of the time')

    def test_a_server_that_only_falls_behind_is_not_called_full(self):
        # It gets to half of its two processors, and stands still when a quarter is asked for.
        with server(0, -1, 0, 400) as (port, worker), subprocess.Popen(
                command(port, '--connections=8', '--server-cpu=25', '--server-processors=2'),
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as running:
            try:
                begin = ''
                for line in running.stdout:
                    begin += line
                    if 'as many requests as are answered' in line:
                        break
                os.kill(worker, signal.SIGSTOP)
                out, wrong = running.communicate(timeout=40)  # it waits 5 s for each of four looks
            finally:
                os.kill(worker, signal.SIGCONT)
                running.kill()
        self.assertNotIn('full', out, begin)
        self.assertEqual(running.returncode, 1, begin + out + wrong)
        self.assertNotIn('latency', out)
        most = float(found(r'(?:it has used|The most was) (\d+\.\d) % of 2 processors', wrong)[1])
        # Where the computer gave it clearly more than the quarter, the reason is certain. Else it
        # did not get that far, and the tool names what it saw instead (what_stops() has its test).
        if most > 31:
            self.assertRegex(wrong, r'^load: the server did not hold a rate for 25 %, and it has '
                                    r'used [3-5]\d\.\d % of 2 processors before\. So it is not '
                                    r'full: ')

    def test_more_processors_than_the_server_may_run_on(self):
        with contextlib.ExitStack() as stack:
            with on_processors(2):
                port, _ = stack.enter_context(server(0))
            done = load(port, '--server-processors=3')
        self.assertEqual((done.returncode, done.stdout), (2, ''))
        self.assertRegex(done.stderr, r'^load: load_plain_serv \(process \d+\) may run on 2 '
                                      r'processors, so --server-processors 3 is too many')

    def test_a_server_whose_threads_choose_other_processors(self):
        told = (r'load_plain_serv \(process \d+\) was started on 1 processor, and its threads may '
                r'run on 2: .* --server-processors 1\b')

        def of(form, *args):
            with contextlib.ExitStack() as stack:
                with on_processors(2):
                    port, _ = stack.enter_context(server(0, -1, 0, 100, form))
                return load(port, '--connections=8', *args)
        # The thread of "late" comes with the load, so only a look after that finds it.
        for form, ends in (('strays', 2), ('late', 1)):
            plain = of(form)
            self.assertEqual(plain.returncode, 0, plain.stderr)
            self.assertRegex(plain.stdout, 'How much the server computed is not known: ' + told)
            self.assertNotIn("server's CPU  ", plain.stdout)
            shares = of(form, '--server-cpu=50')
            self.assertEqual(shares.returncode, ends, shares.stderr)
            self.assertRegex(shares.stderr, '^load: ' + told)
            given = of(form, '--server-processors=1')
            self.assertRegex(given.stdout, r"\nserver's CPU +\d+\.\d %\n")


if __name__ == '__main__':
    main()
