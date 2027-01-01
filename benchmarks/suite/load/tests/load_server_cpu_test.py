#!/usr/bin/env python3
"""What the load tool says of the server's processors, and the rates that it finds for shares of
them, against a server that computes for a set time for each request (plain_server.cpp). How the
search goes on when the server waits is for load_shares_test, which needs no server.

The computer is shared: a case about a share that fails while other programs have the processors, or
hold the server up, is skipped, and the test says so (running.judged).

Usage: load_server_cpu_test.py LOAD PLAIN_SERVER
"""
import contextlib
import os
import re
import unittest

from running import CROWD, found, greedy_on, judged, load, main, number, on_processors, server

# Of a server that computes 400 us for a request, with what the system needs for it: a little under
# 2,500 a second are the whole of its one working thread.
MOST = 2500


class ServersCpu(unittest.TestCase):
    def setUp(self):
        CROWD.begin()

    def worked(self, done):
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)

    @judged
    def test_the_rate_for_a_share_of_the_servers_processors(self):
        with server(0, -1, 0, 400) as (port, _):
            done = load(port, '--connections=16', '--server-cpu=25,75', '--server-processors=1')
        self.worked(done)
        shares = [float(s) for s in re.findall(r"^server's CPU +([0-9.]+) %$", done.stdout, re.M)]
        rates = [int(r.replace(',', '')) for r in
                 re.findall(r'^requests a second +([0-9,]+)$', done.stdout, re.M)]
        self.assertEqual((len(shares), len(rates)), (2, 2), done.stdout)
        for share, rate, asked in zip(shares, rates, (25, 75), strict=True):
            self.assertLess(abs(share - asked), 7, done.stdout)
            self.assertLess(rate, MOST * (asked + 7) / 100, done.stdout)
            self.assertGreater(rate, MOST * (asked - 7) / 100 * 0.8, done.stdout)
        self.assertRegex(done.stdout, r'The server is load_plain_serv \(process \d+\), and a share '
                                      r'is of the 1 processor of --server-processors\.\n')
        self.assertRegex(done.stdout, r'\nThe CPU that load_plain_serv \(process \d+\) used, of 1 '
                                      r'processor\nasked for +used +its busiest thread +'
                                      r'requests a second +P50 +P90 +P99\n'
                                      r'( +\d+ %( +[0-9.]+ %){2} +[0-9,]+( +[0-9.]+ [um]s){3}.*'
                                      r'\n){2}'
                                      r'Two servers at the same share')

    @judged
    def test_a_server_with_one_thread_that_works_is_full_at_its_part(self):
        # Eight threads on two processors, of which one works: a half is all that it can use.
        with contextlib.ExitStack() as stack:
            with on_processors(2):
                port, _ = stack.enter_context(server(0, -1, 0, 400, 'threads'))
            done = load(port, '--connections=16', '--server-cpu=25,75')
        self.worked(done)
        self.assertIn('a share is of the 2 processors that it may run on.\n', done.stdout)
        self.assertRegex(done.stdout, r'\n  75 % is more than this server can use: it is full at '
                                      r'(4[5-9]|50)\.\d % of 2 processors, since one of its '
                                      r'threads computes all the time\.\n')
        rate = number(done.stdout, 'requests a second')
        self.assertTrue(MOST * 0.3 < rate < MOST * 0.65, done.stdout)
        self.assertRegex(done.stdout, r'\n     75 %         -    not reached: at most \d+\.\d % of '
                                      r'2 processors, one of its threads full, [0-9,]+ requests a '
                                      r'second\n')
        # At a quarter of the two, half of the one thread is busy.
        busiest = float(found(r'^its busiest thread +([0-9.]+) %$', done.stdout)[1])
        self.assertTrue(40 < busiest < 62, done.stdout)

    @judged
    def test_a_full_thread_without_a_rate_is_told(self):
        with server(0, -1, 0, 400, 'threads') as (port, _):
            done = load(port, '--connections=16', '--server-processors=4')
        self.worked(done)
        self.assertRegex(done.stdout, r'\nOne thread of the server computed for \d+ % of the time: '
                                      r'it is full')
        self.assertNotIn('waited for something else', done.stdout)

    @judged
    def test_a_child_that_answers_is_the_server_too(self):
        with server(0, -1, 0, 400, 'child') as (port, _):
            done = load(port, '--connections=16', '--server-processors=1')
        self.worked(done)
        share = float(found(r"^server's CPU +([0-9.]+) %$", done.stdout)[1])
        self.assertGreater(share, 85, done.stdout)

    def test_the_tools_own_processor_is_taken_by_another_program(self):
        one = min(os.sched_getaffinity(0))
        # Without a rate it has always something to do: one that sleeps is let in first.
        with server(0) as (port, _), greedy_on(one), on_processors(1):
            done = load(port, '--connections=32')
        self.assertRegex(done.stdout, r"\nThe tool's threads stood in line for a processor for "
                                      r'\d+\.\d % of the time that they wanted one')


if __name__ == '__main__':
    main()
