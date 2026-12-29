#!/usr/bin/env python3
"""The load tool's warm-up against a server that becomes faster while it runs (plain_server.cpp).
A test of its own, since a warm-up lasts up to four times its least time on a busy computer.

Usage: load_warm_up_test.py LOAD PLAIN_SERVER
"""
import re
import unittest

from running import load, main, server


class WarmUp(unittest.TestCase):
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


if __name__ == '__main__':
    main()
