#!/usr/bin/env python3
"""Machine lock for measurements (review 2026-12-09, C-G7).

  lock.py run [--max-load 1.0] [--wait 600] -- CMD ...   # measure CMD under the lock
  lock.py status                                        # who holds it, load, builds
  lock.py status --watch N [--timeout S]                # a line every N s until free
  lock.py wait PID [--every N] [--timeout S]            # until a queued run PID exits

A note left by a holder that died (SIGKILL skips the clean-up) reads as free: the lock is
held only while a process holds its flock and the note's pid is alive.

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
import re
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


NOTE_PID = re.compile(r'\(pid (\d+),')


def alive(pid):
    """Whether process `pid` runs (one of another user's counts; a zombie does not)."""
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        pass
    try:
        with open('/proc/%d/stat' % pid) as f:
            return f.read().rsplit(')', 1)[1].split()[0] != 'Z'
    except (OSError, IndexError):
        return True


def held():
    """Whether the lock is held now: a holder's note alone is not proof, since a run killed
    by SIGKILL leaves its note behind; a lock no process holds can be taken."""
    try:
        fd = os.open(LOCK, os.O_RDONLY)
    except OSError:
        return False
    try:
        fcntl.flock(fd, fcntl.LOCK_SH | fcntl.LOCK_NB)
    except BlockingIOError:
        return True
    finally:
        os.close(fd)
    return False


def state():
    """The lock's state as one phrase: 'free', 'free (stale note: ...)' or the holder."""
    note = holder()
    m = NOTE_PID.search(note)
    if note and held() and (not m or alive(int(m.group(1)))):
        return note
    return 'free (stale note: %s)' % note if note else 'free'


class Busy(Exception):
    pass


@contextlib.contextmanager
def measuring(what, max_load=1.0, wait=600, poll=5, out=sys.stderr):
    """Holds the machine lock while the machine is quiet; yields a dict that receives
    'load_start' and, after the block, 'load_end'. Raises Busy if it cannot."""
    os.makedirs(os.path.dirname(LOCK), exist_ok=True)
    fd = os.open(LOCK, os.O_RDWR | os.O_CREAT, 0o644)
    deadline = time.monotonic() + wait
    acquired = False
    try:
        while True:
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                acquired = True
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
        if acquired:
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


def one_line(now=None):
    """The status as one line: time, lock, load and the number of build processes. `now`:
    the lock's state as already read (so a caller's decision matches the line it printed)."""
    return '%s lock: %s; load %.2f; builds: %d' % (
        time.strftime('%H:%M:%S'), state() if now is None else now, load(), len(builders()))


def cmd_status(a):
    if a.watch:
        # One line every N seconds until the lock is free, or --timeout runs out.
        deadline = time.monotonic() + a.timeout
        while True:
            # One reading per round: deciding on a second one could exit on "free" after
            # printing "held", as the holder let go between the two.
            now = state()
            print(one_line(now), flush=True)
            if now.startswith('free'):
                return 0
            if time.monotonic() + a.watch > deadline:
                print('[lock] still held after %g s' % a.timeout)
                return EX_TEMPFAIL
            time.sleep(a.watch)
    print('lock: %s' % state())
    print('load: %.2f' % load())
    b = builders()
    print('builds: %s' % (', '.join('%s[%d]' % (n, p) for p, n in b) or 'none'))
    return 0


def cmd_wait(a):
    """Waits for process PID (a queued or running `lock.py run`, or a tool measuring under
    the lock) to exit, printing one status line every --every seconds; 75 on --timeout."""
    deadline = time.monotonic() + a.timeout
    start = time.monotonic()
    while alive(a.pid):
        if time.monotonic() + a.every > deadline:
            print('[lock] pid %d still running after %g s' % (a.pid, a.timeout))
            return EX_TEMPFAIL
        print(one_line(), flush=True)
        time.sleep(a.every)
    print('[lock] pid %d exited after %.0f s; %s' % (a.pid, time.monotonic() - start,
                                                     one_line()))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='sub', required=True)
    r = sub.add_parser('run')
    r.add_argument('--max-load', type=float, default=1.0)
    r.add_argument('--wait', type=float, default=600)
    r.add_argument('cmd', nargs=argparse.REMAINDER)
    s = sub.add_parser('status')
    s.add_argument('--watch', type=float, metavar='N', default=0,
                   help='print one line every N seconds until the lock is free')
    s.add_argument('--timeout', type=float, default=3600)
    w = sub.add_parser('wait')
    w.add_argument('pid', type=int)
    w.add_argument('--every', type=float, default=60)
    w.add_argument('--timeout', type=float, default=3600)
    a = ap.parse_args(argv)
    if a.sub == 'run' and a.cmd[:1] == ['--']:
        a.cmd = a.cmd[1:]
    return {'run': cmd_run, 'status': cmd_status, 'wait': cmd_wait}[a.sub](a)


if __name__ == '__main__':
    sys.exit(main())
