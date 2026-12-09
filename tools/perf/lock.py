#!/usr/bin/env python3
"""Machine lock for measurements (review 2026-12-09, C-G7).

  lock.py run [--max-load 1.0] [--wait 600] -- CMD ...   # measure CMD under the lock
  lock.py status                                        # who holds it, load, builds

A measurement takes an exclusive lock shared by every checkout and worktree on the
machine (~/.cache/vtr/perf.lock), then waits until the machine is quiet: the 1-minute
load average below --max-load and no compiler, linker or build driver running outside
the measured command. It refuses (exit 75) when the machine does not get quiet within
--wait seconds, rather than measuring anyway. CMD runs with VTR_PERF_LOCK set to a
description of the lock and the load (benchmark headers print it), and the load at the
start and end is printed and returned to callers using `measuring()`.

Builds do not take the lock: a session that builds while another measures makes the
measurement refuse or record the load, which is the point (S4's baselines were taken at
load 2.7 to 3.5 during its own builds).
"""
import argparse
import contextlib
import fcntl
import os
import subprocess
import sys
import time

LOCK = os.path.join(os.path.expanduser('~'), '.cache', 'vtr', 'perf.lock')
BUILDERS = {'cc1plus', 'cc1', 'clang', 'clang++', 'clang-20', 'clang++-20', 'ld', 'ld.lld',
            'ld.lld-20', 'ninja', 'make', 'cmake', 'lld', 'collect2', 'clang-tidy-20',
            'as'}
EX_TEMPFAIL = 75


def load():
    with open('/proc/loadavg') as f:
        return float(f.read().split()[0])


def builders(exclude=()):
    """Running build processes: (pid, name), skipping the pids in `exclude`."""
    found = []
    for d in os.listdir('/proc'):
        if not d.isdigit() or int(d) in exclude:
            continue
        try:
            with open('/proc/%s/comm' % d) as f:
                name = f.read().strip()
        except OSError:
            continue
        if name in BUILDERS:
            found.append((int(d), name))
    return found


def holder():
    try:
        with open(LOCK) as f:
            return f.read().strip()
    except OSError:
        return ''


class Busy(Exception):
    pass


@contextlib.contextmanager
def measuring(what, max_load=1.0, wait=600, poll=5, out=sys.stderr):
    """Holds the machine lock while the machine is quiet; yields a dict that receives
    'load_start' and, after the block, 'load_end'. Raises Busy if it cannot."""
    os.makedirs(os.path.dirname(LOCK), exist_ok=True)
    fd = os.open(LOCK, os.O_RDWR | os.O_CREAT, 0o644)
    deadline = time.monotonic() + wait
    try:
        while True:
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                if time.monotonic() > deadline:
                    raise Busy('lock held by: %s' % (holder() or 'unknown'))
                time.sleep(poll)
        note = '%s (pid %d, %s)' % (what, os.getpid(), time.strftime('%Y-%m-%d %H:%M:%S'))
        os.ftruncate(fd, 0)
        os.pwrite(fd, note.encode(), 0)
        while True:
            l, b = load(), builders()
            if l < max_load and not b:
                break
            if time.monotonic() > deadline:
                raise Busy('machine not quiet: load %.2f (max %.2f), builds: %s' % (
                    l, max_load, ', '.join('%s[%d]' % (n, p) for p, n in b[:6]) or 'none'))
            time.sleep(poll)
        info = {'load_start': load(), 'note': note}
        print('[lock] held for %s; load %.2f' % (what, info['load_start']), file=out)
        yield info
        info['load_end'] = load()
        print('[lock] released; load at end %.2f' % info['load_end'], file=out)
    finally:
        with contextlib.suppress(OSError):
            os.ftruncate(fd, 0)
        os.close(fd)


def cmd_run(a):
    if not a.cmd:
        sys.exit('lock.py run: give a command after --')
    try:
        with measuring(' '.join(a.cmd)[:120], a.max_load, a.wait) as info:
            env = dict(os.environ, VTR_PERF_LOCK='held, load %.2f at start' % info['load_start'])
            return subprocess.run(a.cmd, env=env).returncode
    except Busy as e:
        print('[lock] refused: %s' % e, file=sys.stderr)
        return EX_TEMPFAIL


def cmd_status(_):
    print('lock: %s' % (holder() or 'free'))
    print('load: %.2f' % load())
    b = builders()
    print('builds: %s' % (', '.join('%s[%d]' % (n, p) for p, n in b) or 'none'))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='sub', required=True)
    r = sub.add_parser('run')
    r.add_argument('--max-load', type=float, default=1.0)
    r.add_argument('--wait', type=float, default=600)
    r.add_argument('cmd', nargs=argparse.REMAINDER)
    sub.add_parser('status')
    a = ap.parse_args()
    if a.sub == 'run' and a.cmd[:1] == ['--']:
        a.cmd = a.cmd[1:]
    return {'run': cmd_run, 'status': cmd_status}[a.sub](a)


if __name__ == '__main__':
    sys.exit(main())
