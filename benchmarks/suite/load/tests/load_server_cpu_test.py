#!/usr/bin/env python3
"""What the load tool says of the server's processors, and the rates that it finds for shares of
them, against a server that computes for a set time for each request (plain_server.cpp).

The computer is shared: when other programs have the processors, or hold the server up, which the
tool says, a case about a share is skipped.

Usage: load_server_cpu_test.py LOAD PLAIN_SERVER
"""
import contextlib
import json
import os
import re
import subprocess
import tempfile
import time
import unittest

from running import command, found, greedy_on, load, main, number, on_processors, server

# Of a server that computes 400 us for a request, with what the system needs for it: a little under
# 2,500 a second are the whole of its one working thread.
MOST = 2500


class ServersCpu(unittest.TestCase):
    def skip_when_crowded(self, done):
        told = done.stdout + done.stderr
        if 'tood in line' in told or 'something held it up' in told:
            self.skipTest('other programs have the processors, as the tool says')
        self.assertEqual(done.returncode, 0, told)

    def test_the_rate_for_a_share_of_the_servers_processors(self):
        with server(0, -1, 0, 400) as (port, _):
            done = load(port, '--connections=16', '--server-cpu=25,75', '--server-processors=1')
        self.skip_when_crowded(done)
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

    def test_a_server_that_waits_gets_more_connections_until_it_has_the_share(self):
        # An answer takes 20 ms, so each connection makes it compute for a fiftieth of the time.
        with server(20_000, -1, 0, 400) as (port, _), tempfile.TemporaryDirectory() as folder:
            kept = os.path.join(folder, 'kept.json')
            done = load(port, '--connections=8', '--server-cpu=5,75', '--server-processors=1',
                        '--result', kept)
            with open(kept, encoding='utf-8') as f:
                loads = json.load(f)['loads']
        # On a crowded computer too: 8 could not hold the rate, and are then said to fall behind.
        self.assertTrue(not loads[1]['runs'] or loads[1]['asked']['connections'] > 32, done.stdout)
        # That the tool stood in line makes its times longer, and changes nothing here.
        told = done.stdout + done.stderr
        if 'Its threads stood in line' in told or 'something held it up' in told:
            self.skipTest('other programs have the server\'s processor, as the tool says')
        self.assertEqual(done.returncode, 0, told)
        # 32 can fill 65 % at most, and 128 fill it.
        self.assertEqual([each['asked']['connections'] for each in loads], [8, 128], done.stdout)
        self.assertLess(abs(loads[1]['runs'][0]['server_share'] - 0.75), 0.07, done.stdout)
        found(r'\n      5 % +[0-9.]+ %.* [um]s(?:    [^w].*)?\n'
              r'     75 % +[0-9.]+ %.* [um]s    with 128 connections', done.stdout)

    def test_a_look_with_more_connections_does_not_count_their_first_second(self):
        # There is no warm-up, and a look is measured for a second. While its connections open and
        # wait for their first answers the server computes less, so 512 were taken where 128 do.
        with server(20_000, -1, 0, 400) as (port, _), subprocess.Popen(
                command(port, '--connections=8', '--server-cpu=75', '--server-processors=1'),
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as running:
            told = ''
            before = 0
            try:
                for line in running.stdout:
                    told += line
                    if 'With 32 connections' in line:
                        break
                    before = time.monotonic()
                took = time.monotonic() - before
            finally:
                running.kill()
        if 'With 32 connections' not in told:
            found('tood in line|something held it up', told)
            self.skipTest('other programs have the processors, as the tool says')
        self.assertGreater(took, 1.95, told)

    def test_the_runs_length_is_chosen_by_how_much_the_share_moves(self):
        with server(0, -1, 0, 400) as (port, _), tempfile.TemporaryDirectory() as folder:
            kept = os.path.join(folder, 'kept.json')
            done = load(port, '--connections=16', '--server-cpu=50', '--server-processors=1',
                        '--seconds-at-most=3', '--result', kept)
            self.skip_when_crowded(done)
            with open(kept, encoding='utf-8') as f:
                its = json.load(f)['loads'][0]
        said = found(r'\n  By all looks near it the rate is ([0-9,]+)\. From one second to the '
                     r'next the share moves by ([0-9.]+) % of the processors \(standard deviation\)'
                     r', so a run takes (\d) s\.\n', done.stdout)
        self.assertEqual((int(said[1].replace(',', '')), said[2], int(said[3])),
                         (its['asked']['rate'], '%.1f' % (100 * its['share_moves']),
                          its['asked']['seconds']))
        # Enough looks near the rate, beside those of the search that were far from it.
        looks = re.findall(r'^  ([0-9,]+) requests a second: [0-9.]+ %$', done.stdout, re.M)
        self.assertGreaterEqual(len(looks), 8, done.stdout)

    def test_a_server_with_one_thread_that_works_is_full_at_its_part(self):
        # Eight threads on two processors, of which one works: a half is all that it can use.
        with contextlib.ExitStack() as stack:
            with on_processors(2):
                port, _ = stack.enter_context(server(0, -1, 0, 400, 'threads'))
            done = load(port, '--connections=16', '--server-cpu=25,75')
        self.skip_when_crowded(done)
        self.assertIn('a share is of the 2 processors that it may run on.\n', done.stdout)
        self.assertRegex(done.stdout, r'\n  75 % is more than this server can use: it is full at '
                                      r'(4[5-9]|50)\.\d % of 2 processors, since one of its '
                                      r'threads computes all the time\.\n')
        rate = number(done.stdout, 'requests a second')
        self.assertTrue(MOST * 0.3 < rate < MOST * 0.65, done.stdout)
        self.assertRegex(done.stdout, r'\n     75 %         -    not reached: at most \d+\.\d % of '
                                      r'2 processors, one of its threads full, [0-9,]+ requests a '
                                      r'second\n')
        self.assertNotIn('looked at for', done.stdout)  # as a machine is, before that is said
        # At a quarter of the two, half of the one thread is busy.
        busiest = float(found(r'^its busiest thread +([0-9.]+) %$', done.stdout)[1])
        self.assertTrue(40 < busiest < 62, done.stdout)

    def test_a_full_thread_without_a_rate_is_told(self):
        with server(0, -1, 0, 400, 'threads') as (port, _):
            done = load(port, '--connections=16', '--server-processors=4')
        self.skip_when_crowded(done)
        self.assertRegex(done.stdout, r'\nOne thread of the server computed for \d+ % of the time: '
                                      r'it is full')
        self.assertNotIn('waited for something else', done.stdout)

    def test_a_child_that_answers_is_the_server_too(self):
        with server(0, -1, 0, 400, 'child') as (port, _):
            done = load(port, '--connections=16', '--server-processors=1')
        self.skip_when_crowded(done)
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
