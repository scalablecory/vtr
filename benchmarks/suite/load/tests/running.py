"""The load tool and its plain server as the tests here start them, and how they read its words."""
import contextlib
import ctypes
import os
import platform
import re
import resource
import struct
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


class Work:
    """What the programs that are started inside `with Work() as work:` did: instructions of their
    own, without the system's (None where the computer has no counter for them), and seconds of
    processor time, with the system's."""
    SYSCALL = {'x86_64': 298, 'aarch64': 241}

    def __enter__(self):
        # struct perf_event_attr (perf_event_open(2)), as it was in its first version: a counter of
        # the hardware, 1: instructions, for children too, which begins with a program's start.
        disabled, inherit, exclude_kernel, exclude_hv, enable_on_exec = 0, 1, 5, 6, 12
        flags = sum(1 << bit for bit in (disabled, inherit, exclude_kernel, exclude_hv,
                                         enable_on_exec))
        what = struct.pack('=IIQQQQQIIQ', 0, 64, 1, 0, 0, 0, flags, 0, 0, 0)
        self.counter = -1
        if platform.machine() in self.SYSCALL:
            self.counter = ctypes.CDLL(None).syscall(self.SYSCALL[platform.machine()], what,
                                                     0, -1, -1, 0)
        self.before = self.used()
        return self

    @staticmethod
    def used():
        use = resource.getrusage(resource.RUSAGE_CHILDREN)
        return use.ru_utime + use.ru_stime

    def __exit__(self, *_):
        self.seconds = self.used() - self.before
        self.instructions = None
        if self.counter >= 0:
            self.instructions = struct.unpack('=Q', os.read(self.counter, 8))[0] or None
            os.close(self.counter)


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
