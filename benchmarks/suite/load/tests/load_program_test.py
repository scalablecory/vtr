#!/usr/bin/env python3
"""The load tool as a person starts it, against a server on the system's own sockets that answers
each request a set time after it came (plain_server.cpp, no line of vtr in it).

The computer is shared, so a time is only bounded from above where a stall cannot reach it (a
median, with room), and from below by the server's delay, which no fault of the computer shortens.

Usage: load_program_test.py LOAD PLAIN_SERVER
"""
import contextlib
import os
import re
import subprocess
import sys
import unittest

LOAD, SERVER = '', ''
UNITS = {'us': 1e-3, 'ms': 1.0, 's': 1e3}


@contextlib.contextmanager
def server(*args):
    """The port of a plain server, which ends with its input."""
    with subprocess.Popen([SERVER, *map(str, args)], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as running:
        try:
            yield int(running.stdout.readline())
        finally:
            running.stdin.close()
            try:
                running.wait(5)
            finally:
                running.kill()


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


def parent(process):
    """The parent of the process of this number; 0 when it is gone."""
    try:
        with open('/proc/%s/stat' % process, encoding='utf-8', errors='replace') as stat:
            return int(stat.read().rsplit(')', 1)[1].split()[1])
    except OSError:
        return 0


def load(port, *args):
    """The tool's run: one of a second, on one thread, unless args say otherwise."""
    words = [LOAD, 'http://127.0.0.1:%d/' % port, '--threads=1', '--runs=1', '--seconds=1',
             '--warm-up=0', *args]
    return subprocess.run(words, capture_output=True, text=True, timeout=30, check=False)


def number(text, name):
    return int(re.search(r'^%s +([0-9,]+)$' % name, text, re.M).group(1).replace(',', ''))


def ms(text, name):
    value, unit = re.search(r'^latency %s +(?:> )?([0-9.]+) (\w+)$' % name, text, re.M).groups()
    return float(value) * UNITS[unit]


class Program(unittest.TestCase):
    def test_the_time_is_the_servers(self):
        with server(20000) as port:
            done = load(port, '--connections=8')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertGreaterEqual(ms(done.stdout, 'P50'), 20)
        self.assertLess(ms(done.stdout, 'P50'), 24)
        self.assertLessEqual(number(done.stdout, 'requests a second'), 8 * 50)
        self.assertGreater(number(done.stdout, 'requests a second'), 8 * 50 * 0.75)

    def test_requests_at_once_wait_beside_each_other(self):
        with server(20000) as port:
            done = load(port, '--connections=2', '--at-once=16')
        self.assertLess(ms(done.stdout, 'P50'), 24)
        self.assertGreater(number(done.stdout, 'requests a second'), 32 * 50 * 0.75)

    def test_a_server_that_stands_still_shows_with_a_rate_and_hides_without(self):
        # Half a second of nothing in the middle of two: a quarter of all requests wait.
        with server(1000, 700, 500) as port:
            done = load(port, '--connections=8', '--seconds=2', '--rate=1000')
        self.assertGreater(ms(done.stdout, 'P90'), 200)
        with server(1000, 700, 500) as port:
            done = load(port, '--connections=8', '--seconds=2')
        self.assertLess(ms(done.stdout, 'P90'), 50)
        self.assertGreater(ms(done.stdout, 'maximum'), 490)

    def test_several_threads_and_runs_add_up(self):
        with server(20000) as port:
            done = load(port, '--connections=9', '--threads=2', '--runs=2', '--rate=200')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn('2 runs of 1 s after 0 s of warm-up, 2 threads make the load', done.stdout)
        self.assertIn('run 2 of 2: ', done.stdout)
        low, high = re.search(r'^requests a second +\d+ +(\d+) +(\d+)$', done.stdout,
                              re.M).groups()
        self.assertTrue(130 < int(low) <= int(high) < 270, done.stdout)

    def test_the_rate_for_a_share_of_the_servers_processor(self):
        # 400 us of computing for a request, and what the system needs for it: a little under
        # 2,500 a second are the whole of its one thread.
        with server(0, -1, 0, 400) as port:
            done = load(port, '--connections=16', '--server-cpu=25,75')
        if 'threads stood in line' in done.stdout + done.stderr:
            self.skipTest('other programs have the processors, as the tool says')
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn('The server is load_plain_serv (process ', done.stdout)
        shares = [float(s) for s in re.findall(r"^server's CPU +([0-9.]+) %$", done.stdout, re.M)]
        rates = [int(r.replace(',', '')) for r in
                 re.findall(r'^requests a second +([0-9,]+)$', done.stdout, re.M)]
        self.assertEqual(len(shares), 2, done.stdout)
        for share, rate, wanted in zip(shares, rates, (25, 75)):
            self.assertLess(abs(share - wanted), 7, done.stdout)
            self.assertLess(rate, 2500 * (wanted + 7) / 100, done.stdout)
            self.assertGreater(rate, 2500 * (wanted - 7) / 100 * 0.8, done.stdout)
        self.assertRegex(done.stdout, r"\nserver's CPU +requests a second +P50 +P90 +P99\n"
                                      r'( +[0-9.]+ % +[0-9,]+( +[0-9.]+ [um]s){3}\n){2}$')

    def test_a_share_that_the_server_does_not_get_to(self):
        with server(20000) as port:
            # It waits, and computes next to nothing.
            done = load(port, '--connections=4', '--server-cpu=50')
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertRegex(done.stderr, r'^load: the server does not stay at 50 % of its 1 '
                                      r'processor, the most was \d+ %\. ')
        self.assertNotIn('latency', done.stdout)

    def test_a_server_whose_processor_is_taken_by_another_program(self):
        # Both on one processor: the server gets half of it, and stands in line as long.
        one = min(os.sched_getaffinity(0))
        with server(0, -1, 0, 400) as port:
            for name in os.listdir('/proc'):
                if name.isdigit() and parent(name) == os.getpid():
                    os.sched_setaffinity(int(name), {one})
            with greedy_on(one):
                done = load(port, '--connections=8', '--server-cpu=90')
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertRegex(done.stderr, r'the most was \d+ %\. Its threads stood in line for a '
                                      r'processor for [2-9]\d\.\d % of the time')

    def test_the_tools_own_processor_is_taken_by_another_program(self):
        ours = os.sched_getaffinity(0)
        one = min(ours)
        with server(0) as port, greedy_on(one):
            os.sched_setaffinity(0, {one})  # the tool's too, which this program starts
            try:
                # Without a rate it has always something to do: one that sleeps is let in first.
                done = load(port, '--connections=32')
            finally:
                os.sched_setaffinity(0, ours)
        self.assertRegex(done.stdout, r"\nThe tool's threads stood in line for a processor for "
                                      r'\d+\.\d % of the time that they wanted one')

    def test_nobody_there(self):
        with server(0) as port:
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
        self.assertIn('connections to one server, not 1000000', done.stderr)


if __name__ == '__main__':
    LOAD, SERVER = sys.argv[1:3]
    unittest.main(argv=sys.argv[:1] + sys.argv[3:])
