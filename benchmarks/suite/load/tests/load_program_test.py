#!/usr/bin/env python3
"""The load tool as a person starts it, against a server on the system's own sockets that answers
each request a set time after it came (plain_server.cpp, no line of vtr in it).

The computer is shared, so a time is only bounded from above where a stall cannot reach it (a
median, with room), and from below by the server's delay, which no fault of the computer shortens.
How many requests end in a second falls with the time that the tool waits for a processor (240 of
400 were seen at 98 %), so it is bounded only by what a tool that does less at once could reach.
The exact figures are those of load_worker_test, on virtual time.

Usage: load_program_test.py LOAD PLAIN_SERVER
"""
import re
import unittest

from running import PROGRAMS, Work, load, main, ms, number, server


class Program(unittest.TestCase):
    def test_the_time_is_the_servers(self):
        with server(20000) as (port, _):
            done = load(port, '--connections=8')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertGreaterEqual(ms(done.stdout, 'P50'), 20)
        self.assertLess(ms(done.stdout, 'P50'), 40)  # as two requests behind each other have
        self.assertLessEqual(number(done.stdout, 'requests a second'), 8 * 50)
        self.assertGreater(number(done.stdout, 'requests a second'), 2 * 50)  # 2 connections' most

    def test_requests_at_once_wait_beside_each_other(self):
        with server(20000) as (port, _):
            done = load(port, '--connections=2', '--at-once=16')
        self.assertLess(ms(done.stdout, 'P50'), 40)
        self.assertGreater(number(done.stdout, 'requests a second'), 8 * 50)  # 4 at once

    def costs(self, most_instructions, most_us, *args, form=''):
        """The tool's own work for a request, the least of three runs: on a busy computer fewer
        answers come with one read, and each costs up to twice as much. What the system does for
        it is in the processor time alone."""
        with open(PROGRAMS['load'], 'rb') as program:
            bounded = b'__asan_init' not in program.read()  # which does several times the work
        tries = []
        for _ in range(3):
            with server(0, -1, 0, 0, form) as (port, _):
                with Work() as work:
                    done = load(port, '--connections=8', '--at-once=8', *args)
            self.assertEqual(done.returncode, 0, done.stderr)
            count = number(done.stdout, 'requests a second')
            self.assertGreater(count, 1000)
            tries.append(((work.instructions or 0) / count, work.seconds * 1e6 / count))
            print('for a request: %d instructions, %.2f us' % tries[-1])
            if not bounded or tries[-1] < (most_instructions, 0) and tries[-1][1] < most_us:
                return
        self.fail('over %d instructions or %.1f us: %s' % (most_instructions, most_us, tries))

    def test_the_work_for_a_request(self):
        self.costs(5000, 3)

    def test_the_work_for_a_request_by_http2(self):
        self.costs(12000, 3.5, '--http2', form='h2')

    def test_a_server_that_stands_still_shows_with_a_rate_and_hides_without(self):
        # Half a second of nothing in the middle of two: a quarter of all requests wait.
        with server(1000, 700, 500) as (port, _):
            done = load(port, '--connections=8', '--seconds=2', '--rate=1000')
        self.assertGreater(ms(done.stdout, 'P90'), 200)
        with server(1000, 700, 500) as (port, _):
            done = load(port, '--connections=8', '--seconds=2')
        self.assertLess(ms(done.stdout, 'P90'), 50)
        self.assertGreater(ms(done.stdout, 'maximum'), 490)

    def test_several_threads_and_runs_add_up(self):
        with server(20000) as (port, _):
            done = load(port, '--connections=9', '--threads=2', '--runs=2', '--rate=200')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn('2 runs of 1 s without a warm-up, 2 threads make the load', done.stdout)
        self.assertIn('run 2 of 2: ', done.stdout)
        low, high = re.search(r'^requests a second +\d+ +(\d+) +(\d+)$', done.stdout,
                              re.M).groups()
        self.assertTrue(130 < int(low) <= int(high) < 270, done.stdout)

    def test_a_server_that_becomes_faster_is_measured_when_it_has(self):
        # 5 ms for each request in the first 3 seconds, and then 1 ms. So the fourth second is
        # not like the third, and the warm-up has to go on for longer than the 4 s.
        for args, least in ((['--warm-up=4'], 5), (['--warm-up=1', '--rate=50'], 2)):
            with server(0, -1, 0, 1000, 'cold') as (port, _):
                done = load(port, '--connections=4', *args)
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertIn('\nWarming the server up for ', '\n' + done.stdout)
            took = re.search(r'\n1 run of 1 s after (\d+) s of warm-up, ', done.stdout)
            self.assertTrue(least <= int(took.group(1)) <= 4 * least, done.stdout)

    def test_nobody_there(self):
        with server(0) as (port, _):
            pass
        done = load(port)
        self.assertEqual(done.returncode, 1)
        self.assertEqual(done.stderr, 'load: 127.0.0.1:%d: nobody answers there\n' % port)
        self.assertEqual(done.stdout, '')

    def test_words_that_make_no_sense(self):
        done = load(1, '--runs=0')
        self.assertEqual(done.returncode, 2)
        self.assertIn('--runs takes a whole number from 1 to 1000, not "0"', done.stderr)
        done = load(1, '--connections=1000000')
        self.assertEqual(done.returncode, 2)
        self.assertRegex(done.stderr, r'ports for [0-9,]+ connections to one address, not for '
                                      r'1,000,000\. .* add --addresses \d+\n$|ulimit -Hn')

    def test_ten_thousand_connections(self):
        # Each request has its own connection, and waits no longer for that than with few. Other
        # programs only make a time longer (a median of 9.7 ms was seen), and not each time; a
        # tool that is slow with many connections is so in every run.
        times = []
        with server(2000) as (port, _):
            while len(times) < 8 and min(times, default=99) >= 2.7:
                done = load(port, '--connections=10000', '--rate=2000')
                self.assertEqual(done.returncode, 0, done.stderr)
                self.assertIn('HTTP/1.1, 10,000 connections,', done.stdout)
                self.assertNotIn('lost', done.stdout)
                times.append(ms(done.stdout, 'P50'))
        self.assertLess(min(times), 2.7, times)

    def test_the_connections_go_to_all_addresses(self):
        def came(port, address):
            """The connections of the run there: this side ended them, so the system keeps them."""
            there = '%02X00007F:%04X' % (address, port)
            count = 0
            for name in ('tcp', 'tcp6'):
                with open('/proc/net/' + name, encoding='ascii') as lines:
                    count += sum(line.split()[2].endswith(there) for line in lines)
            return count
        with server(1000, -1, 0, 0, 'two') as (port, _):
            done = load(port, '--connections=20', '--addresses=2')
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertGreaterEqual(came(port, 2), 10)
            self.assertLess(came(port, 2), 13)
            more = load(port, '--addresses=3')
        self.assertEqual(more.returncode, 1)
        self.assertIn('nobody answers at 127.0.0.3:%d: with --addresses 3 ' % port, more.stderr)


if __name__ == '__main__':
    main()
