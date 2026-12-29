"""The load tool and its plain server as the tests here start them, and how they read its words."""
import contextlib
import re
import subprocess
import sys
import unittest

PROGRAMS = {}  # 'load' and 'server': their paths
UNITS = {'us': 1e-3, 'ms': 1.0, 's': 1e3}


@contextlib.contextmanager
def server(*args):
    """The port of a plain server and the process that answers; it ends with its input."""
    with subprocess.Popen([PROGRAMS['server'], *map(str, args)], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as running:
        try:
            yield tuple(map(int, running.stdout.readline().split()))
        finally:
            running.stdin.close()
            try:
                running.wait(5)
            finally:
                running.kill()


def load(port, *args, scheme='http'):
    """The tool's run: one of a second, on one thread, unless args say otherwise."""
    words = [PROGRAMS['load'], '%s://127.0.0.1:%d/' % (scheme, port), '--threads=1', '--runs=1',
             '--seconds=1', '--warm-up=0', *args]
    return subprocess.run(words, capture_output=True, text=True, timeout=30, check=False)


def number(text, name):
    """The one value of this row of the table."""
    return int(re.search(r'^%s +([0-9,]+)$' % name, text, re.M).group(1).replace(',', ''))


def ms(text, name):
    """The one time of this row."""
    value, unit = re.search(r'^latency %s +(?:> )?([0-9.]+) (\w+)$' % name, text, re.M).groups()
    return float(value) * UNITS[unit]


def main():
    """Runs the caller's cases: TEST.py LOAD PLAIN_SERVER [unittest's words]."""
    PROGRAMS['load'], PROGRAMS['server'] = sys.argv[1:3]
    unittest.main(argv=sys.argv[:1] + sys.argv[3:])
