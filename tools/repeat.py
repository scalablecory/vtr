#!/usr/bin/env python3
"""Runs one command, or one of the tools' test files, many times and says how often it failed.

    tools/repeat.py N [-j J] [--timeout S] [--stop K] -- COMMAND [ARG...]
    tools/repeat.py TEST_FILE [N] [-j J] [--timeout S] [--stop K]

For what fails a few times of a hundred: finds it, and shows after a repair that it is gone.
A COMMAND runs N times, one at a time (-j: more); a TEST_FILE (python3 FILE) 200 times, eight at a
time. A run that ends with another status than 0, or takes longer than --timeout (300 s), has
failed, and nothing that it started stays behind. It stops when K runs have failed (--stop; 0:
never).

At the end: how many passed, the spread of the times, each kind of failure once with how often it
came and its last lines, and where the output of each failed run and of the slowest one is (in
build/logs/repeat-NAME/, which the next call of the same name empties). Numbers and times are left
out when two failures are compared. Exit status: 0 when every run passed, 1 when one failed, 2 for
a wrong call.

For one ctest test, `tools/check.py test NAME --repeat N` builds it first."""
import argparse
import collections
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
import os
import re
import shutil
import statistics
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mutate import contain  # noqa: E402  nothing that a run started outlives it

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOGS = os.path.join(ROOT, 'build', 'logs')
TIMEOUT = 300
TEST_RUNS, TEST_JOBS = 200, 8  # of a test file
LAST = 12  # lines of a failure that are printed
KINDS = 3  # different failures that are printed


def arguments(argv):
    """(command, its name, the options), or ValueError with what is wrong with the call."""
    command = None
    if '--' in argv:
        command = argv[argv.index('--') + 1:]
        argv = argv[:argv.index('--')]
        if not command:
            raise ValueError('no command after --')
    ap = argparse.ArgumentParser(description=__doc__, usage=argparse.SUPPRESS,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('what', nargs='+', help=argparse.SUPPRESS)
    ap.add_argument('-j', '--jobs', type=int, help='runs at a time')
    ap.add_argument('--timeout', type=float, default=TIMEOUT, help='seconds of one run')
    ap.add_argument('--stop', type=int, default=0, metavar='K', help='stop after K failures')
    a = ap.parse_args(argv)
    if command is None:
        path = a.what.pop(0)
        if not path.endswith('.py') or not os.path.isfile(path):
            raise ValueError('%s is no test file (a command goes after N --)' % path)
        command = [sys.executable, path]
        a.jobs = a.jobs or TEST_JOBS
    a.name = re.sub(r'[^A-Za-z0-9_-]+', '_', os.path.splitext(os.path.basename(
        command[-1] if command[0] == sys.executable else command[0]))[0]) or 'command'
    counts = a.what or [str(TEST_RUNS)]
    if len(counts) != 1 or not counts[0].isdigit() or int(counts[0]) < 1:
        raise ValueError('how many runs? A number, not %s' % ' '.join(counts))
    a.count, a.jobs = int(counts[0]), a.jobs or 1
    if a.jobs < 1 or a.timeout <= 0 or a.stop < 0:
        raise ValueError('-j and --timeout take a number over 0, --stop one from 0')
    return command, a


def one_run(command, log, timeout):
    """(what failed or None, seconds), its output in the file `log`."""
    start = time.monotonic()
    with open(log, 'w', encoding='utf-8') as f:
        try:
            p = contain.run(command, timeout=timeout, stdin=subprocess.DEVNULL, stdout=f,
                            stderr=subprocess.STDOUT)
            why = None if p.returncode == 0 else 'exit status %d' % p.returncode
        except subprocess.TimeoutExpired:
            why = 'ended after %g s' % timeout
    return why, time.monotonic() - start


def kind(why, text):
    """What two failures have in common when they are the same one."""
    lines = [l for l in text.splitlines() if l.strip()][-LAST:]
    return why, re.sub(r'0x[0-9a-f]+|\d+', '#', '\n'.join(lines))


def run_all(command, a, where, one=one_run, tell=print):
    """[(number, what failed or None, seconds, log)] of the runs that ended, in that order."""
    ended, waiting, running, said = [], iter(range(1, a.count + 1)), {}, time.monotonic()
    pool = ThreadPoolExecutor(a.jobs)
    try:
        while True:
            failed = sum(bool(r[1]) for r in ended)
            while len(running) < a.jobs and not (a.stop and failed >= a.stop):
                number = next(waiting, None)
                if number is None:
                    break
                log = os.path.join(where, '%d.log' % number)
                running[pool.submit(one, command, log, a.timeout)] = number, log
            if not running:
                return ended
            for done in wait(running, return_when=FIRST_COMPLETED).done:
                number, log = running.pop(done)
                ended.append((number, *done.result(), log))
            if time.monotonic() - said > 60:
                said = time.monotonic()
                tell('repeat: %d of %d runs, %d failed' % (
                    len(ended), a.count, sum(bool(r[1]) for r in ended)), flush=True)
    except KeyboardInterrupt:
        # A thread cannot be interrupted. When this process goes, the supervisor over each run
        # (mutate/contain.py) ends it.
        tell('\n'.join(['repeat: interrupted'] + (report(ended, a.count) if ended else [])),
             flush=True)
        os._exit(130)
    finally:
        pool.shutdown(cancel_futures=True)


def report(ended, count):
    """The lines about the runs `ended`; the output of those that passed is deleted, but for the
    slowest one's."""
    failed = sorted(r for r in ended if r[1])
    times = [r[2] for r in ended]
    slowest = max(ended, key=lambda r: r[2])
    lines = ['repeat: %d of %d passed; %.2f / %.2f / %.2f s (min / median / max)%s' % (
        len(ended) - len(failed), len(ended), min(times), statistics.median(times), max(times),
        '; stopped, %d of %d did not run' % (count - len(ended), count)
        if len(ended) < count else '')]
    kinds = collections.defaultdict(list)
    for r in failed:
        with open(r[3], encoding='utf-8', errors='replace') as f:
            text = f.read()
        kinds[kind(r[1], text)].append((r, text))
    most = sorted(kinds.values(), key=lambda same: -len(same))
    for same in most[:KINDS]:
        (number, why, seconds, log), text = same[0]
        lines.append('%d time(s), first in run %d: %s (%.2f s)' % (
            len(same), number, why, seconds))
        lines += ['    ' + l[:200] for l in text.splitlines() if l.strip()][-LAST:] or [
            '    no output']
        logs = [os.path.relpath(r[3], ROOT) for r, _ in same]
        lines.append('    log: ' + ', '.join(logs[:5]) + (
            ' and %d more' % (len(logs) - 5) if logs[5:] else ''))
    if most[KINDS:]:
        lines.append('and %d other kinds of failure, in runs %s' % (
            len(most) - KINDS, ', '.join(str(same[0][0][0]) for same in most[KINDS:])))
    lines.append('slowest: run %d, %.2f s, log: %s' % (
        slowest[0], slowest[2], os.path.relpath(slowest[3], ROOT)))
    for r in ended:
        if not r[1] and r is not slowest:
            os.remove(r[3])
    return lines


def main(argv):
    try:
        command, a = arguments(argv)
    except ValueError as e:
        print('repeat.py: %s' % e, file=sys.stderr)
        return 2
    if not shutil.which(command[0]):
        print('repeat.py: no program %s' % command[0], file=sys.stderr)
        return 2
    where = os.path.join(LOGS, 'repeat-' + a.name)
    shutil.rmtree(where, ignore_errors=True)
    os.makedirs(where)
    ended = run_all(command, a, where)
    print('\n'.join(report(ended, a.count)))
    return 1 if any(r[1] for r in ended) else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
