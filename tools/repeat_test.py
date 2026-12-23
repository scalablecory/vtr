"""`check.py test NAME --repeat N [--load K] [--before DIR]`: one test run N times, one line
for them all. With --before, the binaries `build --at REV --out DIR` left in DIR run in turn
with this tree's, so a change of load meets both."""
import contextlib
import os
import re
import statistics
import subprocess
import sys

# A busy process of --load: it ends with the program that started it, however that ends.
BUSY = 'import os, sys\nwhile os.getppid() == int(sys.argv[1]):\n    pass\n'
# Properties that only ctest applies: a test with one cannot be run without it.
CTEST_ONLY = ('WILL_FAIL', 'PASS_REGULAR_EXPRESSION', 'FAIL_REGULAR_EXPRESSION')


@contextlib.contextmanager
def busy(count):
    """COUNT processes that each keep a core busy while the block runs."""
    running = []
    try:
        for _ in range(count):
            running.append(subprocess.Popen([sys.executable, '-c', BUSY, str(os.getpid())]))
        yield
    finally:
        for p in running:
            p.kill()
        for p in running:
            p.wait()


def before_command(command, build_dir, before):
    """COMMAND with each existing file of BUILD_DIR it names taken from the directory BEFORE
    instead. ValueError when BEFORE lacks one, or the command names none: a run of a mix of
    old and new files says nothing."""
    missing, swapped = [], []

    def swap(m):
        path = m.group(0)
        if not os.path.isfile(path):
            return path
        old = os.path.join(os.path.abspath(before), os.path.basename(path))
        (swapped if os.path.isfile(old) else missing).append(os.path.basename(path))
        return old
    rx = re.compile(re.escape(build_dir + os.sep) + r'[^\s,;:=]+')
    out = [rx.sub(swap, a) for a in command]
    if missing:
        raise ValueError('%s has no %s' % (before, ', '.join(missing)))
    if not swapped:
        raise ValueError('the test\'s command names no file of the build tree')
    return out


def ctest_only(props):
    """The property that keeps a test from running without ctest, or None."""
    return next((p for p in CTEST_ONLY if props.get(p)), None)


def summary(runs, wanted, loads, load):
    """'P of N passed; ...' for RUNS, [(passed, seconds)]."""
    times = [s for _, s in runs]
    return '%d of %d passed; %.1f / %.1f / %.1f s (min / median / max); load %.1f to %.1f%s' % (
        sum(ok for ok, _ in runs), wanted, min(times), statistics.median(times), max(times),
        min(loads), max(loads), ', %d busy process(es) of ours' % load if load else '')


def repeat(sides, count, load, keep, loadavg=lambda: os.getloadavg()[0]):
    """Runs each of SIDES, [(label, run)], COUNT times, in turn. run() is (outcome, seconds,
    log, excerpt), outcome 'ok', 'fail' or 'skip'; keep(log) saves a failed run's log. A
    side whose test skips is not run again. [(label, passed every time, summary, [line of
    each run that did not pass])]."""
    runs = {label: [] for label, _ in sides}
    failed = {label: [] for label, _ in sides}
    skipped, loads = set(), [loadavg()]
    with busy(load):
        for i in range(1, count + 1):
            for label, run in sides:
                if label in skipped:
                    continue
                outcome, seconds, log, excerpt = run()
                runs[label].append((outcome == 'ok', seconds))
                loads.append(loadavg())
                if outcome == 'skip':
                    skipped.add(label)
                    failed[label].append('run %d SKIPPED (whole or in part), not passed; not '
                                         'run again' % i)
                elif outcome != 'ok':
                    failed[label].append('run %d (%.1f s): %s; log: %s' % (
                        i, seconds, (excerpt or ['no output'])[0].strip()[:160], keep(log)))
    return [(label, len(runs[label]) == count and all(ok for ok, _ in runs[label]),
             summary(runs[label], count, loads, load), failed[label]) for label, _ in sides]
