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
    """What the server prints: its port, and the process that answers, or the fingerprint of its
    certificate. It ends with its input."""
    with subprocess.Popen([PROGRAMS['server'], *map(str, args)], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as running:
        try:
            yield tuple(int(word) if len(word) < 12 else word
                        for word in running.stdout.readline().split())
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


@contextlib.contextmanager
def on_processors(count):
    """What is started within may use so many processors."""
    ours = os.sched_getaffinity(0)
    os.sched_setaffinity(0, set(sorted(ours)[:count]))
    try:
        yield
    finally:
        os.sched_setaffinity(0, ours)


def command(port, *args, scheme='http'):
    """The tool's words: for one run of a second, on one thread, unless args say otherwise."""
    return [PROGRAMS['load'], '%s://127.0.0.1:%d/' % (scheme, port), '--threads=1', '--runs=1',
            '--seconds=1', '--warm-up=0', *args]


def load(port, *args, scheme='http'):
    return subprocess.run(command(port, *args, scheme=scheme), capture_output=True, text=True,
                          timeout=30, check=False)


def found(pattern, text):
    """Where the text has the pattern. A failure shows the whole text."""
    its = re.search(pattern, text, re.M)
    if its is None:
        raise AssertionError('there is no %r in:\n%s' % (pattern, text))
    return its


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


def bound_work(case, most_instructions, most_us, begin, run):
    """The tool's own work for a request, the least of three runs: on a busy computer fewer
    answers come with one read, and each costs up to twice as much. What the system does for it is
    in the processor time alone. `begin()` starts a server, and `run(what it prints)` the tool."""
    with open(PROGRAMS['load'], 'rb') as program:
        bounded = b'__asan_init' not in program.read()  # which does several times the work
    tries = []
    for _ in range(3):
        with begin() as told:
            with Work() as work:
                done = run(told)
        case.assertEqual(done.returncode, 0, done.stderr)
        count = number(done.stdout, 'requests a second')
        case.assertGreater(count, 1000)
        tries.append(((work.instructions or 0) / count, work.seconds * 1e6 / count))
        print('for a request: %d instructions, %.2f us' % tries[-1])
        if not bounded or tries[-1] < (most_instructions, 0) and tries[-1][1] < most_us:
            return
    case.fail('over %d instructions or %.1f us: %s' % (most_instructions, most_us, tries))


def number(text, name):
    """The one value of this row of the table."""
    return int(found(r'^%s +([0-9,]+)$' % name, text)[1].replace(',', ''))


def ms(text, name):
    """The one time of this row."""
    value, unit = found(r'^latency %s +(?:> )?([0-9.]+) (\w+)$' % name, text).groups()
    return float(value) * UNITS[unit]


def main():
    """Runs the caller's cases: TEST.py LOAD PLAIN_SERVER [unittest's words]."""
    PROGRAMS['load'], PROGRAMS['server'] = sys.argv[1:3]
    unittest.main(argv=sys.argv[:1] + sys.argv[3:])
