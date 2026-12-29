#!/usr/bin/env python3
"""The load tool as a person starts it, against a server on the system's own sockets that answers
each request a set time after it came (plain_server.cpp, no line of vtr in it).

The computer is shared, so a time is only bounded from above where a stall cannot reach it (a
median, with room), and from below by the server's delay, which no fault of the computer shortens.

Usage: load_program_test.py LOAD PLAIN_SERVER
"""
import contextlib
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
