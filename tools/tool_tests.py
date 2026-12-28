#!/usr/bin/env python3
"""tools/ci/unit_tests.py with a limit on the time of each test file, for tools/commit_checks.py:

    tools/tool_tests.py [--of FILE... | --affected | --documents]     as unit_tests.py takes them

A file is ended when it has run ten times as long as it did when it last passed in this checkout
(build/ci-logs/unit-tests.json), but never before 60 s, for a busy machine makes a short test many
times longer, and always at 600 s. One that never passed here has 300 s. What it was doing is
printed, the stack of each thread, with its name; it counts as failed, and its time and that of
any other failed file is not kept as the usual one. All that a file started ends with it, also
when it passed (mutate/contain.py)."""
import os
import signal
import subprocess
import sys
import tempfile
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [TOOLS, os.path.join(TOOLS, 'ci')]
from mutate import contain  # noqa: E402
import unit_tests  # noqa: E402

TIMES = 10
LEAST, MOST, UNKNOWN = 60, 600, 300  # seconds
# `python3 -m unittest`, which writes every thread's stack to its output after argv[1] seconds:
# from a thread that needs no lock of Python's, so also when a test hangs in a system call.
START = '''import faulthandler, sys
faulthandler.dump_traceback_later(float(sys.argv.pop(1)))
from unittest import main
sys.argv[0] = 'python3 -m unittest'
main(module=None)'''


def limit(usual, times=TIMES, least=LEAST, most=MOST, unknown=UNKNOWN):
    """How many seconds a test file has that took `usual` when it last passed, or None."""
    return unknown if usual is None else min(most, max(least, times * usual))


def run_file(directory, name, env, seconds, usual=None):
    """unit_tests.run_file with a limit: (status, tests run, seconds, output)."""
    start = time.monotonic()
    # The output goes to a file: a pipe is read until the last process that holds it has ended.
    with tempfile.TemporaryDirectory(prefix='vtr-unit-') as cwd, tempfile.TemporaryFile(
            'w+', encoding='utf-8', errors='replace') as said:
        try:
            status = contain.run(
                [sys.executable, '-c', START, str(seconds), 'discover', '-q', '-s', directory,
                 '-p', name], timeout=seconds + 2, env=dict(env, VTR_OPENED_BY=name), cwd=cwd,
                stdin=subprocess.DEVNULL, stdout=said, stderr=subprocess.STDOUT).returncode
        except subprocess.TimeoutExpired:
            status = None
        said.seek(0)
        out = said.read()
    took = time.monotonic() - start
    if status is None:
        out += '\n[FAIL] %s was ended after %.0f s: %s. Above is what it was doing.' % (
            name, took, 'it never passed here, and such a file has %g s' % seconds
            if usual is None else 'it took %.1f s when it last passed' % usual)
    ran = unit_tests.RAN.findall(out)
    return 1 if status is None else status, int(ran[-1]) if ran else 0, took, out


def main(argv, root=unit_tests.deps_reach.ROOT, limit_of=limit, **kwargs):
    usual = unit_tests.read_times(os.path.join(root, 'build', 'ci-logs', 'unit-tests.json'))
    failed = set()

    def bounded(directory, name, env):
        result = run_file(directory, name, env, limit_of(usual.get(name)), usual.get(name))
        if result[0]:  # so it is of a file without a test too
            failed.add(name)
        return result

    def keep(path, times):
        unit_tests.write_json(path, {n: usual.get(n) if n in failed else s
                                     for n, s in times.items() if n not in failed or n in usual})

    before = unit_tests.run_file, unit_tests.write_times
    unit_tests.run_file, unit_tests.write_times = bounded, keep
    try:
        return unit_tests.main(argv, root, **kwargs)
    finally:
        unit_tests.run_file, unit_tests.write_times = before


def interrupted(*_):
    """On a Ctrl-C, or commit_checks.py's, which reaches this process alone: passed on to the tests
    that run, for each clears up after itself then. Their supervisors, each the first of its
    session, go on until they have ended."""
    for pid in contain.descendants():
        try:
            if os.getsid(pid) != pid:
                os.kill(pid, signal.SIGINT)
        except OSError:
            pass  # it has ended
    raise KeyboardInterrupt


if __name__ == '__main__':
    signal.signal(signal.SIGINT, interrupted)
    sys.exit(main(sys.argv[1:]))
