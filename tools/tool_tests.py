#!/usr/bin/env python3
"""tools/ci/unit_tests.py with a limit on the time of each test file, for tools/commit_checks.py:

    tools/tool_tests.py [--of FILE... | --affected | --documents]     as unit_tests.py takes them

A file is ended when it has run ten times as long as it did when it last passed in this checkout
(build/ci-logs/unit-tests.json), but never before 60 s, for a busy machine makes a short test many
times longer, and always at 600 s. One that never passed here has 300 s. What it was doing is
printed, the stack of each thread, with its name; it counts as failed, and its time and that of
any other failed file is not kept as the usual one. All that it started ends with it."""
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
    with tempfile.TemporaryDirectory(prefix='vtr-unit-') as cwd, subprocess.Popen(
            [sys.executable, '-c', START, str(seconds), 'discover', '-q', '-s', directory, '-p',
             name], env=dict(env, VTR_OPENED_BY=name), text=True, cwd=cwd, errors='replace',
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as p:
        try:
            out, late = p.communicate(timeout=seconds + 2)[0], False
        except subprocess.TimeoutExpired:
            late = True
            for pid in [p.pid, *contain.descendants(p.pid)]:
                try:
                    os.kill(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
            out = p.communicate()[0]
    took = time.monotonic() - start
    if late:
        out += '\n[FAIL] %s was ended after %.0f s: %s. Above is what it was doing.' % (
            name, took, 'it never passed here, and such a file has %g s' % seconds
            if usual is None else 'it took %.1f s when it last passed' % usual)
    ran = unit_tests.RAN.findall(out)
    return p.returncode or int(late), int(ran[-1]) if ran else 0, took, out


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


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
