"""Whether a mutation run is changing the checkout's sources, for what builds or tests them.

A build beside a run compiles a mutant into its programs, and nothing says so: an image
built beside one once measured 2,128 bytes more. So the commands that build refuse to start
while a run holds the checkout's lock (apply.take_lock), and while the original of a mutated
file is still in build/mutate/, which a killed run leaves behind. The run's own builds are
processes below it and go on, a `check.py gate` or `ci.sh` stage in an oracle too.
tools/commit_checks.py refuses then as well: `git add` takes the mutant that is in the file.

    tools/mutate/held.py    prints why nothing may be built, and exits 2; else 0

`check.py` also runs where there is no flock (Windows): no mutation run does, so there the
lock is never held."""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))


def ancestors():
    """The PIDs of the processes above this one."""
    out, pid = [], os.getppid()
    while pid > 0 and pid not in out:
        out.append(pid)
        try:
            with open('/proc/%d/stat' % pid, encoding='utf-8', errors='replace') as f:
                pid = int(f.read().rpartition(')')[2].split()[1])  # `PID (NAME) STATE PPID`
        except OSError:
            break
    return out


def holder(root):
    """The PID, as text, of the run that holds the lock of the checkout at `root` ('?' while
    it has not written it), or None."""
    try:
        import fcntl
        f = open(os.path.join(root, 'build', 'mutate', 'lock'), encoding='utf-8')
    except (ImportError, OSError):
        return None
    with f:
        try:
            # Shared, and dropped at once: apply.take_lock tries again for that long.
            fcntl.flock(f, fcntl.LOCK_SH | fcntl.LOCK_NB)
        except BlockingIOError:
            return f.read().strip() or '?'
    return None


BUILD = 'a build could hold one of its mutants: wait for it to end, or build in another worktree'
COMMIT = 'what you stage or commit could be one of its mutants: wait for it to end ' \
         '(tools/wait.py --pid %s --cap 0), then look at `git diff --cached` and stage again ' \
         'what you staged meanwhile'


def refusal(root=ROOT, why=BUILD):
    """Why nothing may be built in the checkout at `root` now (or, with COMMIT as `why`,
    nothing committed), or None."""
    pid = holder(root)
    if pid:
        if pid.isdigit() and int(pid) in ancestors():
            return None
        return '[REFUSED] tools/mutate.py (PID %s) is changing this checkout\'s sources, so ' \
            % pid + why.replace('%s', pid)
    try:
        left = [n for n in os.listdir(os.path.join(root, 'build', 'mutate'))
                if n.endswith('.orig')]
    except OSError:
        left = []
    if left and holder(root):  # they are of a run that has started since
        return refusal(root, why)
    if left:
        return '[REFUSED] a mutation run was killed and left %d mutated file(s) in this ' \
               'checkout: put them back with tools/mutate.py --restore' % len(left)
    return None


def stop_if_held(root=ROOT):
    """Ends the program, with the status 2, when nothing may be built."""
    why = refusal(root)
    if why:
        print(why)
        sys.exit(2)


if __name__ == '__main__':
    stop_if_held()
