"""The load tool and its plain server as the tests here start them, and how they read its words."""
import contextlib
import ctypes
import functools
import os
import platform
import re
import resource
import struct
import subprocess
import sys
import threading
import time
import unittest

PROGRAMS = {}  # 'load', 'server' and what main() was given: their paths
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
    done = subprocess.run(command(port, *args, scheme=scheme), capture_output=True, text=True,
                          timeout=30, check=False)
    CROWD.words += [done.stdout, done.stderr]
    return done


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
    """The tool's own work for a request, the least of several runs. `begin()` starts a server, and
    `run(what it prints)` the tool, in a test that is alone().

    The instructions are its program's own, and a server that answers all requests of a connection
    in one piece keeps them the same on a busy computer. The time has the system's part as well,
    but other programs make it longer, on the other half of the core too: it only counts where the
    processor does not tell instructions."""
    with open(PROGRAMS['load'], 'rb') as program:
        bounded = b'__asan_init' not in program.read()  # which does several times the work
    tries = []
    for _ in range(5):
        with begin() as told:
            with Work() as work:
                done = run(told)
        case.assertEqual(done.returncode, 0, done.stderr)
        count = number(done.stdout, 'requests a second')
        case.assertGreater(count, 1000)
        tries.append(((work.instructions or 0) / count, work.seconds * 1e6 / count))
        print('for a request: %d instructions, %.2f us' % tries[-1])
        instructions, us = tries[-1]
        if not bounded or (instructions < most_instructions if instructions else us < most_us):
            return
    case.fail('over %d instructions or %.1f us: %s' % (most_instructions, most_us, tries))


def number(text, name):
    """The one value of this row of the table."""
    return int(found(r'^%s +([0-9,]+)$' % name, text)[1].replace(',', ''))


def ms(text, name):
    """The one time of this row."""
    value, unit = found(r'^latency %s +(?:> )?([0-9.]+) (\w+)$' % name, text).groups()
    return float(value) * UNITS[unit]


def alone():
    """Starts this test again among no other processes and connections. To find its server the tool
    reads what the system tells of each: hundreds of millions of instructions on a computer that
    does much, which a test of its work would count."""
    if os.environ.get('VTR_LOAD_ALONE') != '1':
        os.execvpe('unshare', ['unshare', '-Urnpf', '--mount-proc', '--kill-child', sys.executable,
                               *sys.argv], {**os.environ, 'VTR_LOAD_ALONE': '1'})
    subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)


class Crowd:
    """Whether other programs kept this test, or the load tool, from the processors since begin():
    a thread here wants one a hundred times a second, and the tool says it itself."""
    # Seconds. The longest wait was 3 to 5 ms on a quiet computer, and 15 to 85 beside two builds
    # of the whole tree, where the machines' cases all passed.
    HELD_UP = 0.1
    # What the tool says of itself or of its server.
    TOLD = re.compile('tood in line|something held it up')

    def __init__(self):
        self.longest, self.words, self.asks = 0, [], None

    def begin(self):
        self.longest, self.words = 0, []
        if self.asks is None:
            self.asks = threading.Thread(target=self.ask, daemon=True)
            self.asks.start()

    def ask(self):
        while True:
            due = time.monotonic() + 0.01
            time.sleep(0.01)
            self.longest = max(self.longest, time.monotonic() - due)

    def why(self):
        """Why nothing can be judged now, or None."""
        if self.longest >= self.HELD_UP:
            what = 'this test waited %d ms for one' % (1000 * self.longest)
        elif any(map(self.TOLD.search, self.words)):
            what = 'the load tool says so'
        else:
            return None
        return 'the computer is busy: other programs have its processors (%s; the load is %.1f)' % (
            what, os.getloadavg()[0])


CROWD = Crowd()


def judged(test):
    """A case that only a computer with time for it can fail. Its checks are made on a busy one
    too; when one fails there, or the tool does not end in time, the case is skipped, and main()
    says so."""
    @functools.wraps(test)
    def run(*args):
        try:
            test(*args)
        except (AssertionError, subprocess.TimeoutExpired) as failure:
            why = CROWD.why()
            if why is None:
                raise
            print(failure)
            raise unittest.SkipTest(why) from failure
    return run


def ended(result):
    """The exit status for what unittest gives. A skip is told in the words that check.py knows
    (tools/known_skips.json), for which it is no pass."""
    for case, why in result.skipped:
        print('SKIPPED: %s\nSKIP: %s' % (case.id(), why), flush=True)
    if result.skipped:
        # Below ctest, which begins each line with a number, check.py looks for this one.
        print('%d cases, %d skipped' % (result.testsRun, len(result.skipped)), flush=True)
    return 0 if result.testsRun and result.wasSuccessful() else 1


def main(*more):
    """Runs the caller's cases: TEST.py LOAD PLAIN_SERVER [unittest's words]. `more` names the
    programs that stand behind these two."""
    names = 'load', 'server', *more
    words = 1 + len(names)
    PROGRAMS.update(zip(names, sys.argv[1:words], strict=True))
    sys.exit(ended(unittest.main(argv=sys.argv[:1] + sys.argv[words:], exit=False).result))
