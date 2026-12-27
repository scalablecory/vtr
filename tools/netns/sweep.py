#!/usr/bin/env python3
"""Starts two programs over a range of times between their starts, and says at which it goes wrong:

    tools/netns/sweep.py 'COMMAND A' 'COMMAND B' --later FROM TO STEP --bad REGEX [--good REGEX]
        [--count 3] [--seconds 10] [--setup 'COMMANDS'] [-j 4] [--logs DIR]

B starts so many seconds after A; a negative time starts B first, so `--later -1 1 0.1` tries both
orders. Programs that find each other are wrong within a window that may be a tenth of a second
wide, and a test with one time between the starts does not know of it.

Each trial has namespaces of its own (network, processes, mounts, host name), where only `lo` is
and where all ends with the trial. `--setup` is run there first by a shell, for links and what the
programs want in /run; it and the two are shell commands, so "again after an end" is a command too
('timeout 3 ./b; ./b'). A trial ends `--seconds` after the second start, or when both have ended, or
as soon as a line of either matches `--bad`, which is a failure, or `--good`: one after which
nothing bad can come. A trial without a `--good` line, when that is given, and one in which a
program ended by itself with a failure count as `no answer`, not as passed.

It says first how many trials there are and how long they take, then a line for each time, and
last the range of the failures. `--logs` keeps what each trial printed, with the ms since the first
start: B+0.6-2.log is the second trial of that time.

Exit: 0 no failure, 1 at least one, 2 none but a trial without an answer, or a usage error."""
import argparse
import collections
from concurrent.futures import ThreadPoolExecutor
import contextlib
import json
import math
import os
import re
import signal
import subprocess
import sys
import threading
import time

NAMESPACES = ['unshare', '--user', '--map-root-user', '--net', '--mount', '--uts', '--pid',
              '--fork', '--kill-child', '--mount-proc']
MOST = 2000  # trials


def trial_here(given):
    """One trial, as the first process of its namespaces: prints [ms, who, line] in JSON, then
    ["end", why, how late the second start was]."""
    print_lock, began, matched = threading.Lock(), [None], threading.Event()
    seen = []

    def say(*words):
        with print_lock:
            print(json.dumps(words), flush=True)

    def read(name, process):
        for raw in process.stdout:
            line = raw.decode(errors='replace').rstrip('\n')
            say(round(1000 * (time.monotonic() - began[0])), name, line)
            for which in ('bad', 'good'):
                if given[which] and re.search(given[which], line):
                    seen.append(which)
                    matched.set()

    subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)
    if given['setup']:
        p = subprocess.run(['sh', '-ec', given['setup']], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, errors='replace')
        if p.returncode:
            return say('end', 'the setup failed (%d): %s' % (p.returncode, p.stdout.strip()), 0)
    order = [('A', given['a']), ('B', given['b'])]
    if given['later'] < 0:
        order.reverse()
    running, late = {}, 0
    for name, command in order:
        if running:
            due = began[0] + abs(given['later'])
            time.sleep(max(0, due - time.monotonic()))
            late = time.monotonic() - due
        began[0] = began[0] or time.monotonic()
        # In a group of its own: a shell's children end with it.
        running[name] = subprocess.Popen(['sh', '-c', command], stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT, start_new_session=True)
        threading.Thread(target=read, args=(name, running[name]), daemon=True).start()
    end, broken = time.monotonic() + given['seconds'], None
    while time.monotonic() < end and not matched.wait(0.02):
        ended = {name: p.poll() for name, p in running.items()}
        broken = next(('%s ended with %d' % each for each in ended.items() if each[1]), None)
        if broken or None not in ended.values():
            break
    time.sleep(0.1)  # a line that was on its way
    for p in running.values():
        with contextlib.suppress(ProcessLookupError):
            os.killpg(p.pid, signal.SIGKILL)
    why = 'bad' if 'bad' in seen else broken if broken else \
        'no line matched --good' if given['good'] and 'good' not in seen else 'passed'
    return say('end', why, late)


def trial(given, log=None):
    """(what came of it, how late the second start was) of one trial in namespaces of its own."""
    p = subprocess.run([*NAMESPACES, sys.executable, os.path.abspath(__file__), '--trial',
                        json.dumps(given)], stdin=subprocess.DEVNULL, capture_output=True,
                       text=True)
    lines = [json.loads(l) for l in p.stdout.splitlines() if l.startswith('[')]
    if log:
        with open(log, 'w', encoding='utf-8') as f:
            f.writelines('%6d %s %s\n' % tuple(l) for l in lines if l[0] != 'end')
            f.write('%s%s\n' % (p.stderr, lines[-1][1] if lines else 'nothing ran'))
    if not lines or lines[-1][0] != 'end':
        return 'the trial broke off: %s' % (p.stderr.strip().splitlines() or ['?'])[-1], 0
    return lines[-1][1:]


def times(start, stop, step):
    count = math.floor((stop - start) / step + 1e-6) + 1
    return [round(start + i * step, 6) + 0.0 for i in range(count)]


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if argv[:1] == ['--trial']:
        return trial_here(json.loads(argv[1]))
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('a')
    ap.add_argument('b')
    ap.add_argument('--later', nargs=3, type=float, required=True, metavar=('FROM', 'TO', 'STEP'))
    ap.add_argument('--bad', required=True, metavar='REGEX')
    ap.add_argument('--good', metavar='REGEX')
    ap.add_argument('--count', type=int, default=3)
    ap.add_argument('--seconds', type=float, default=10)
    ap.add_argument('--setup', default='')
    ap.add_argument('-j', '--jobs', type=int, default=4)
    ap.add_argument('--logs', metavar='DIR')
    a = ap.parse_args(argv)
    if a.later[2] <= 0 or a.later[1] < a.later[0] or a.count < 1 or a.jobs < 1:
        ap.error('--later FROM TO STEP goes up in steps over 0; --count and -j are at least 1')
    for regex in filter(None, (a.bad, a.good)):
        try:
            re.compile(regex)
        except re.error as e:
            ap.error('%r is no regular expression: %s' % (regex, e))
    later = times(*a.later)
    if len(later) * a.count > MOST:
        ap.error('%d trials, over %d' % (len(later) * a.count, MOST))
    if a.logs:
        os.makedirs(a.logs, exist_ok=True)
    whole = sum(a.seconds + abs(t) for t in later) * a.count / a.jobs
    print('sweep: %d trials, %d times by %d, %d at once: up to %.1f min' % (
        len(later) * a.count, len(later), a.count, a.jobs, whole / 60), flush=True)
    print('B starts    failed', flush=True)
    bad, silent, worst = [], collections.Counter(), 0
    with ThreadPoolExecutor(a.jobs) as pool:
        jobs = {t: [pool.submit(trial, {'a': a.a, 'b': a.b, 'later': t, 'bad': a.bad,
                                        'good': a.good, 'seconds': a.seconds, 'setup': a.setup},
                                a.logs and os.path.join(a.logs, 'B%+g-%d.log' % (t, n + 1)))
                    for n in range(a.count)] for t in later}
        for t in later:
            got = [j.result() for j in jobs[t]]
            failed = sum(why == 'bad' for why, _ in got)
            others = [why for why, _ in got if why not in ('bad', 'passed')]
            worst = max([worst, *(late for _, late in got)])
            bad += [t] * failed
            silent.update(others)
            print('%+8g s  %d of %d%s%s' % (
                t, failed, a.count, '  ' + '#' * failed if failed else '',
                ', %d no answer' % len(others) if others else ''), flush=True)
    for why, n in silent.most_common():
        print('sweep: no answer in %d: %s' % (n, why))
    total = len(later) * a.count
    print('sweep: %d of %d trials failed%s%s; no start was over %.0f ms late' % (
        len(bad), total, ', B from %+g to %+g s after A' % (min(bad), max(bad)) if bad else '',
        ', %d gave no answer' % silent.total() if silent else '', math.ceil(1000 * worst)))
    return 1 if bad else 2 if silent else 0


if __name__ == '__main__':
    sys.exit(main())
