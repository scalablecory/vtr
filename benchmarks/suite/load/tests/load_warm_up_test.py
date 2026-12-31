#!/usr/bin/env python3
"""The load tool's warm-up against a server that becomes faster while it runs (plain_server.cpp),
and what the tool says when it stood still itself.
A test of its own, since a warm-up lasts up to four times its least time on a busy computer.

Usage: load_warm_up_test.py LOAD PLAIN_SERVER
"""
import signal
import subprocess
import time
import unittest

from running import command, found, load, main, server


class WarmUp(unittest.TestCase):
    def test_a_server_that_becomes_faster_is_measured_when_it_has(self):
        # 5 ms for each request in the first 3 seconds, and then 1 ms. So the fourth second is
        # not like the third, and the warm-up has to go on for longer than the 4 s.
        for args, least in ((['--warm-up=4'], 5), (['--warm-up=1', '--rate=50'], 2)):
            with server(0, -1, 0, 1000, 'cold') as (port, _):
                done = load(port, '--connections=4', *args)
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertIn('\nWarming the server up for ', '\n' + done.stdout)
            took = found(r'^1 run of 1 s after (\d+) s of warm-up, ', done.stdout)
            self.assertTrue(least <= int(took[1]) <= 4 * least, done.stdout)

    def test_a_tool_that_stands_still_says_so(self):
        # For 100 ms of 3 s, with all its connections busy; and by a rate, a fifth of what the
        # server can do, so that no line of its own hides them.
        for args in ([], ['--rate=200']):
            with server(0, -1, 0, 1000) as (port, _), subprocess.Popen(
                    command(port, '--connections=4', '--seconds=3', *args),
                    stdout=subprocess.PIPE, text=True) as tool:
                try:
                    time.sleep(1.5)
                    tool.send_signal(signal.SIGSTOP)
                    time.sleep(0.1)
                    tool.send_signal(signal.SIGCONT)
                    said = tool.communicate(timeout=20)[0]
                finally:
                    tool.kill()
            its = found(r'^For (\d+\.\d) % of the time the tool itself stood still, at most '
                        r'(\d+(?:\.\d+)?) ms at once: ', said)
            self.assertGreater(float(its[1]), 3.2)
            self.assertGreater(float(its[2]), 97)


if __name__ == '__main__':
    main()
