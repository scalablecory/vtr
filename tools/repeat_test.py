"""`check.py test NAME --repeat N [--load K] [--before DIR]`: one test run N times, one line
for them all. With --before, the binaries `build --at REV --out DIR` left in DIR run in turn
with this tree's, so a change of load meets both."""
import collections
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
# Of what differed between the runs: characters of a line, and lines.
SHOWN, MOST = 120, 8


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


def summary(runs, loads, load):
    """'P of N passed, S skipped, F failed; ...' for RUNS, [(outcome, seconds)]."""
    times, many = [s for _, s in runs], collections.Counter(outcome for outcome, _ in runs)
    others = ''.join(', %d %s' % (many[o], word) for o, word in (
        ('skip', 'skipped'), ('fail', 'failed')) if many[o])
    return '%d of %d passed%s; %.1f / %.1f / %.1f s (min / median / max); load %.1f to %.1f%s' % (
        many['ok'], len(runs), others, min(times), statistics.median(times), max(times),
        min(loads), max(loads), ', %d busy process(es) of ours' % load if load else '')


def own_lines(out, direct):
    """The lines that the test itself printed: those that `ctest -V` numbers, all but this tool's
    own when it ran without ctest (`direct`). Each run has a temporary directory of its own
    (test_tmp.py), which is no difference."""
    lines = re.sub(r'vtr-t-\w+/\d+', 'TMPDIR', out).splitlines()[1:]  # without the command
    if direct:
        return [l for l in lines if l.strip() and not l.startswith('check.py: ')]
    return [m.group(1) for m in map(re.compile(r'\d+: (.*\S)').match, lines) if m]


def differing(printed):
    """What was not the same in every run: the lines about it, none when all runs printed the
    same. `printed`: the own_lines of each run. Lines are compared by how often a run has them, in
    whatever order; those that differ in their numbers alone are one, a time in each run."""
    runs = [collections.defaultdict(collections.Counter) for _ in printed]
    for lines, found in zip(printed, runs):
        for line in lines:
            found[re.sub(r'0x[0-9a-f]+|\d+(\.\d+)?', '#', line)][line] += 1
    some, numbers = [], []
    for shape in dict.fromkeys(s for found in runs for s in found):
        counts = [found[shape].total() if shape in found else 0 for found in runs]
        kinds = {frozenset(found[shape].items()) for found in runs if shape in found}
        example = next(iter(next(found[shape] for found in runs if shape in found)))
        if len(set(counts)) > 1:
            times = collections.Counter(counts)
            some.append('%s: %s' % (example[:SHOWN], ', '.join(
                '%s in %d run(s)' % ('%d times' % n if n else 'not', times[n])
                for n in sorted(times, reverse=True))))
        elif len(kinds) > 1:
            numbers.append('%s: other numbers in %d of %d runs' % (
                example[:SHOWN], len(runs) - collections.Counter(
                    frozenset(found[shape].items()) for found in runs).most_common(1)[0][1],
                len(runs)))
    if not some and not numbers:
        return []
    found = some + numbers
    return ['the runs did not print the same: %d line(s) are not in each as often, %d have other '
            'numbers' % (len(some), len(numbers))] + ['  ' + l for l in found[:MOST]] + (
                ['  and %d more' % (len(found) - MOST)] if found[MOST:] else [])


def repeat(sides, count, load, keep, loadavg=lambda: os.getloadavg()[0]):
    """Runs each of SIDES, [(label, run)], COUNT times, in turn. run() is (outcome, seconds,
    log, excerpt), outcome 'ok', 'fail' or 'skip'; keep(log) saves a failed run's log. A run
    that skipped counts as neither of the others: a busy computer may judge the next one.
    [(label, 'ok', 'fail' when a run failed, or 'skip', summary, [line of each run that failed,
    and one of those that skipped])]."""
    runs = {label: [] for label, _ in sides}
    failed = {label: [] for label, _ in sides}
    loads = [loadavg()]
    with busy(load):
        for i in range(1, count + 1):
            for label, run in sides:
                outcome, seconds, log, excerpt = run()
                runs[label].append((outcome, seconds))
                loads.append(loadavg())
                if outcome == 'fail':
                    failed[label].append('run %d (%.1f s): %s; log: %s' % (
                        i, seconds, (excerpt or ['no output'])[0].strip()[:160], keep(log)))
    out = []
    for label, _ in sides:
        got = [outcome for outcome, _ in runs[label]]
        skips = [str(i) for i, outcome in enumerate(got, 1) if outcome == 'skip']
        said = ['SKIPPED, whole or in part, and not passed: run %s' % ', '.join(skips)] \
            if skips else []
        out.append((label, next((o for o in ('fail', 'skip') if o in got), 'ok'),
                    summary(runs[label], loads, load), failed[label] + said))
    return out
