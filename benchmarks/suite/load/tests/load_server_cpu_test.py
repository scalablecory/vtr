#!/usr/bin/env python3
"""What the load tool says of the server's processors, and the rates that it finds for shares of
them, against a server that computes for a set time for each request (plain_server.cpp).

The computer is shared: when other programs have the processors, which the tool says, a case
about a share is skipped.

Usage: load_server_cpu_test.py LOAD PLAIN_SERVER
"""
import contextlib
import os
import re
import subprocess
import sys
import unittest

from running import load, main, server

# Of a server that computes 400 us for a request, with what the system needs for it: a little under
# 2,500 a second are the whole of its one working thread.
MOST = 2500


@contextlib.contextmanager
def greedy_on(processor):
    """A program that computes without end on this processor."""
    with subprocess.Popen([sys.executable, '-c', 'print(1, flush=True)\nwhile True: pass'],
                          stdout=subprocess.PIPE) as greedy:
        try:
            greedy.stdout.readline()
            os.sched_setaffinity(greedy.pid, {processor})
            yield
        finally:
            greedy.kill()


@contextlib.contextmanager
def on_processors(count):
    """What is started within may use so many processors."""
    ours = os.sched_getaffinity(0)
    os.sched_setaffinity(0, set(sorted(ours)[:count]))
    try:
        yield
    finally:
        os.sched_setaffinity(0, ours)


class ServersCpu(unittest.TestCase):
    def shares(self, done, wanted, processors):
        """Checks the share and the rate that were found for each wanted one, by the table."""
        if 'tood in line' in done.stdout + done.stderr:
            self.skipTest('other programs have the processors, as the tool says')
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        found = [float(s) for s in re.findall(r"^server's CPU +([0-9.]+) %$", done.stdout, re.M)]
        rates = [int(r.replace(',', '')) for r in
                 re.findall(r'^requests a second +([0-9,]+)$', done.stdout, re.M)]
        self.assertEqual(len(found), len(wanted), done.stdout)
        for share, rate, asked in zip(found, rates, wanted):
            self.assertLess(abs(share - asked), 7, done.stdout)
            self.assertLess(rate, MOST * processors * (asked + 7) / 100, done.stdout)
            self.assertGreater(rate, MOST * processors * (asked - 7) / 100 * 0.8, done.stdout)

    def test_the_rate_for_a_share_of_the_servers_processors(self):
        with server(0, -1, 0, 400) as (port, _):
            done = load(port, '--connections=16', '--server-cpu=25,75', '--server-processors=1')
        self.shares(done, (25, 75), 1)
        self.assertRegex(done.stdout, r'The server is load_plain_serv \(process \d+\), and a share '
                                      r'is of the 1 processor of --server-processors\.\n')
        self.assertRegex(done.stdout, r'\nThe CPU that load_plain_serv \(process \d+\) used, of 1 '
                                      r'processor\nasked for +used +its busiest thread +'
                                      r'requests a second +P50 +P90 +P99\n'
                                      r'( +\d+ %( +[0-9.]+ %){2} +[0-9,]+( +[0-9.]+ [um]s){3}.*'
                                      r'\n){2}'
                                      r'Two servers at the same share')

    def test_a_server_with_one_thread_that_works_is_full_at_its_part(self):
        # Eight threads on two processors, of which one works: a half is all that it can use.
        with contextlib.ExitStack() as stack:
            with on_processors(2):
                port, _ = stack.enter_context(server(0, -1, 0, 400, 'threads'))
            done = load(port, '--connections=16', '--server-cpu=25,75')
        if 'tood in line' in done.stdout + done.stderr:
            self.skipTest('other programs have the processors, as the tool says')
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn('a share is of the 2 processors that it may run on.\n', done.stdout)
        self.assertRegex(done.stdout, r'\n  75 % is more than this server can use: it is full at '
                                      r'(4[5-9]|50)\.\d % of 2 processors, since one of its '
                                      r'threads computes all the time\.\n')
        rate = int(re.search(r'^requests a second +([0-9,]+)$', done.stdout,
                             re.M).group(1).replace(',', ''))
        self.assertTrue(MOST * 0.3 < rate < MOST * 0.65, done.stdout)
        self.assertRegex(done.stdout, r'\n     75 %         -    full at \d+\.\d % of 2 '
                                      r'processors\n')
        # At a quarter of the two, half of the one thread is busy.
        busiest = float(re.search(r'^its busiest thread +([0-9.]+) %$', done.stdout,
                                  re.M).group(1))
        self.assertTrue(40 < busiest < 62, done.stdout)

    def test_a_full_thread_without_a_rate_is_told(self):
        with server(0, -1, 0, 400, 'threads') as (port, _):
            done = load(port, '--connections=16', '--server-processors=4')
        if 'tood in line' in done.stdout:
            self.skipTest('other programs have the processors, as the tool says')
        self.assertRegex(done.stdout, r'\nOne thread of the server computed for \d+ % of the time: '
                                      r'it is full')
        self.assertNotIn('waited for something else', done.stdout)

    def test_a_child_that_answers_is_the_server_too(self):
        with server(0, -1, 0, 400, 'child') as (port, _):
            done = load(port, '--connections=16', '--server-cpu=50', '--server-processors=1')
        self.shares(done, (50,), 1)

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
        with server(20000) as (port, _):
            # It waits, and computes next to nothing.
            done = load(port, '--connections=4', '--server-cpu=50,60', '--server-processors=1')
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertRegex(done.stderr, r'^load: the server does not stay at 50 %\. The most was '
                                      r'\d+\.\d % of 1 processor\. It waited for something else')
        self.assertNotIn('latency', done.stdout)
        rows = re.findall(r'\n +\d0 % +- +at most \d+\.\d % of 1 processor: it waited', done.stdout)
        self.assertEqual(len(rows), 2, done.stdout)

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

    def test_the_tools_own_processor_is_taken_by_another_program(self):
        one = min(os.sched_getaffinity(0))
        # Without a rate it has always something to do: one that sleeps is let in first.
        with server(0) as (port, _), greedy_on(one), on_processors(1):
            done = load(port, '--connections=32')
        self.assertRegex(done.stdout, r"\nThe tool's threads stood in line for a processor for "
                                      r'\d+\.\d % of the time that they wanted one')


if __name__ == '__main__':
    main()
