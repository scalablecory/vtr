"""One ninja at a time in a build directory. Two at once write the same .ninja_log and
.ninja_deps: each loses what the other noted, and the build then says "still out of date" of
what it has just made (B88).

    with build_turn.turn(build_dir) as late:
        if late:    # why there was no turn
        ...

A tool of ours holds a flock on BUILD_DIR/.vtr-turn, which the kernel takes back when the
process ends, however it ends. Who has it then looks for a ninja that runs there without it:
one typed by hand, or one whose check.py was killed. What has ended holds nothing. A `ninja -n`
or `-t`, which builds nothing, is not waited for.

It waits BOUND seconds at most, and says so with a line when it begins to. It does not see a
ninja by hand that begins after it, nor, where there is no /proc, one without the lock; where
there is no flock (Windows) it waits for nobody."""
import contextlib
import os
import threading
import time

try:
    import fcntl
except ImportError:
    fcntl = None
from mutate import held

BOUND, LOOK = 600, 0.2  # seconds
mine = threading.local()  # .dirs: where this thread has its turn already


def runs_in(pid, build_dir, proc='/proc'):
    """Whether the process `pid` is a ninja that builds in `build_dir`, a path without links."""
    try:
        with open('%s/%s/comm' % (proc, pid), encoding='utf-8', errors='replace') as f:
            if f.read().strip() != 'ninja':
                return False
        if os.readlink('%s/%s/cwd' % (proc, pid)) != build_dir:
            return False
        with open('%s/%s/cmdline' % (proc, pid), encoding='utf-8', errors='replace') as f:
            return not {'-n', '-t'} & set(f.read().split('\0'))
    except OSError:  # it has ended, or is somebody else's
        return False


def builder(build_dir, proc='/proc'):
    """The PID of a ninja that builds in `build_dir`, or None. One that started this process, for
    a step of its build, is none: it waits for us."""
    try:
        pids = [p for p in os.listdir(proc) if p.isdigit()]
    except OSError:
        return None
    above = None
    for pid in pids:
        if runs_in(pid, build_dir, proc):
            above = held.ancestors() if above is None else above
            if int(pid) not in above:
                return int(pid)
    return None


def locked(f, reads):
    if fcntl is None:
        return True
    try:
        fcntl.flock(f, (fcntl.LOCK_SH if reads else fcntl.LOCK_EX) | fcntl.LOCK_NB)
    except BlockingIOError:
        return False
    return True


@contextlib.contextmanager
def turn(build_dir, bound=BOUND, reads=False):
    """Holds the turn in `build_dir` for the block: '', or why there is none after `bound`
    seconds. A thread that has it gets it again. With `reads`, for a dry run, others that read
    may run beside it, and only a build waits."""
    place = os.path.realpath(build_dir)
    dirs = mine.__dict__.setdefault('dirs', set())
    if place in dirs or not os.path.isdir(place):
        yield ''
        return
    end, told = time.monotonic() + bound, False
    with open(os.path.join(place, '.vtr-turn'), 'a+', encoding='utf-8') as f:
        has = False
        while True:
            has = has or locked(f, reads)
            pid = builder(place) if has else None
            if has and pid is None:
                break
            if has:
                who = 'a ninja (PID %d)' % pid
            else:
                f.seek(0)
                who = 'another build (PID %s)' % (f.read().strip() or '?')
            if time.monotonic() >= end:
                yield '%s still runs in %s after %d s' % (who, os.path.relpath(place), bound)
                return
            if not told:
                told = True
                print('[note] waiting for %s in %s, %d s at most' % (
                    who, os.path.relpath(place), bound), flush=True)
            time.sleep(LOOK)
        if not reads:
            f.truncate(0)
            f.write('%d\n' % os.getpid())
            f.flush()
        dirs.add(place)
        try:
            yield ''
        finally:
            dirs.discard(place)
            if not reads:
                f.truncate(0)
