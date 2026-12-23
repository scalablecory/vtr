"""`--list` and `--estimate`: what a run would do and what it would cost, without running it.
Each selected entry's oracle is one of three kinds:

  cmd    a shell command (a tool's unit tests): no build
  host   a binary of a linux-* preset (a library's test, a twin), also when a script runs it
         (a TAP or namespace wrapper): a rebuild of the mutated unit and the binary's link,
         then the run
  image  a test of a cross or kvm preset, or another script test (a QEMU image, a
         footprint): an image build, then a boot

The cost is a range: each distinct oracle's baseline once, however many specs share it, then
every entry's compile check and mutant. An oracle's part is taken from

  1. what it took here before (times.py);
  2. else the middle half of what other oracles of its kind took;
  3. else GUESS below.

The builds of a baseline are not in the range: they cost nothing in a built tree and can be
an hour in a new one, so they are given apart ("first builds up to")."""
import os

from . import times

# (low, high) seconds, for what was never timed. The low ends are near what whole runs took
# per entry (tools.md A5: 3 to 8 s for library tests, under 1 s for unit tests).
GUESS = {'mutant cmd': (0.3, 10), 'mutant host': (3, 35), 'mutant image': (15, 180),
         'run cmd': (0.3, 10), 'run host': (0.2, 5), 'run image': (5, 60),
         'build cmd': (0, 0), 'build host': (0, 30), 'build image': (0, 120),
         'compile': (0.1, 5)}
# A measured time holds for another run within these factors: the machine is shared.
SPREAD = (0.8, 1.3)
# Fewer timed oracles of a kind than this say nothing about the kind.
ENOUGH = 3


def ctest_costs(root, preset):
    """{test name: average seconds} from build/PRESET's CTestCostData.txt ({} without it):
    its `NAME RUNS AVERAGE` lines (the failed tests' names after its `---` line have one
    field)."""
    path = os.path.join(root, 'build', preset, 'Testing', 'Temporary', 'CTestCostData.txt')
    out = {}
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                parts = line.split()
                if len(parts) == 3:
                    try:
                        out[parts[0]] = float(parts[2])
                    except ValueError:
                        pass
    except OSError:
        pass
    return out


def kind(m, preset, tests):
    """'cmd', 'host' or 'image' for the entry `m` (`tests(preset)` as for --check-spec:
    {ctest name: sources, None for a script test}, or None when unreadable; its `wraps`,
    when it has one, gives {ctest name: whether it is a script run on a binary the preset
    builds})."""
    if m.get('cmd'):
        return 'cmd'
    preset = m.get('preset') or preset
    if not preset.startswith('linux-'):
        return 'image'
    known = tests(preset) if tests else None
    wraps = (tests.wraps(preset) if hasattr(tests, 'wraps') else None) or {}
    names = [n for n in m.get('test', '').split(',') if n]
    if known is not None and any(known.get(n, ()) is None and not wraps.get(n)
                                 for n in names):
        return 'image'
    return 'host'


def middle(values):
    """The lower and upper quartile of `values`."""
    v = sorted(values)
    quarter = (len(v) - 1) // 4
    return v[quarter], v[len(v) - 1 - quarter]


class Costs:
    """Ranges from the recorded times `known` (times.known) of the tree at `root`."""

    def __init__(self, known, preset, tests, root):
        self.known, self.preset, self.tests, self.root = known, preset, tests, root
        self.kinds, self.ctest = {}, {}

    def of_kind(self, part, k):
        """The range of the timed oracles of kind `k`, or None with too few."""
        if (part, k) not in self.kinds:
            means = [sum(v) / len(v) for key, v in self.known[part].items()
                     if v and self.known['kind'].get(key) == k]
            self.kinds[part, k] = middle(means) if len(means) >= ENOUGH else None
        return self.kinds[part, k]

    def ctest_time(self, m):
        """What ctest measured for the entry's tests, 0 for one it never timed."""
        if m.get('cmd'):
            return 0
        p = m.get('preset') or self.preset
        if p not in self.ctest:
            self.ctest[p] = ctest_costs(self.root, p)
        return sum(self.ctest[p].get(n, 0) for n in m['test'].split(',') if n)

    def range(self, part, m):
        """((low, high), basis) of `part` ('run', 'build' or 'mutant') for the entry's
        oracle; basis is 'measured', 'similar' or 'guessed'."""
        own = self.known[part].get(times.oracle_name(m, self.preset))
        if own:
            return (min(own) * SPREAD[0], max(own) * SPREAD[1]), 'measured'
        k = kind(m, self.preset, self.tests)
        like = self.of_kind(part, k)
        low, high = like or GUESS['%s %s' % (part, k)]
        t = self.ctest_time(m) if part != 'build' else 0
        if t:
            low, high = max(low, t * SPREAD[0]), max(high, low + t * SPREAD[1])
        return (low, high), 'similar' if like else 'guessed'

    def compile(self, m):
        own = self.known['compile'].get(times.compile_name(m, self.preset))
        if own:
            return min(own) * SPREAD[0], max(own) * SPREAD[1]
        means = [sum(v) / len(v) for v in self.known['compile'].values() if v]
        return middle(means) if len(means) >= ENOUGH else GUESS['compile']


class Total:
    """The low and high seconds of a selection, its first builds, and what they rest on."""

    def __init__(self):
        self.entries, self.low, self.high, self.builds = 0, 0.0, 0.0, 0.0
        self.basis = {'measured': 0, 'similar': 0, 'guessed': 0}

    def add(self, r):
        self.low, self.high = self.low + r[0], self.high + r[1]

    def merge(self, other):
        self.entries += other.entries
        self.add((other.low, other.high))
        self.builds += other.builds
        for b, n in other.basis.items():
            self.basis[b] += n

    def text(self):
        """`4 to 9 min (80 of 90 entries measured, 10 guessed)`."""
        out = span(self.low, self.high)
        if self.builds >= 60:
            out += ', first builds up to %s more' % duration(self.builds)
        n = self.basis
        if not self.entries:
            return out
        if n['measured'] == self.entries:
            return out + ' (measured)'
        parts = ['%d of %d entries measured' % (n['measured'], self.entries)]
        if n['similar']:
            parts.append('%d from similar ones' % n['similar'])
        if n['guessed']:
            parts.append('%d guessed' % n['guessed'])
        return out + ' (%s)' % ', '.join(parts)


def total(sel, costs, seen, baseline=True):
    """The Total of a spec's selected entries. `seen` holds the oracles an earlier spec's
    baseline ran, which are not run again. `baseline` False: --no-baseline."""
    t = Total()
    for _, m in sel:
        t.entries += 1
        t.add(costs.compile(m))
        r, basis = costs.range('mutant', m)
        t.add(r)
        t.basis[basis] += 1
        key = times.oracle_name(m, costs.preset)
        if key in seen or not baseline:
            continue
        seen.add(key)
        t.add(costs.range('run', m)[0])
        t.builds += costs.range('build', m)[0][1]
    return t


def summary(groups, preset, tests, tree, baseline=True):
    """(the lines of --estimate: per spec its selected entries by kind and their cost, then
    with several specs the whole; the whole's Total)."""
    costs = Costs(times.known(tree), preset, tests, tree.root)
    lines, whole, seen = [], Total(), set()
    for name, sel in groups:
        t = total(sel, costs, seen, baseline)
        whole.merge(t)
        kinds = [kind(m, preset, tests) for _, m in sel]
        lines.append('mutate: %s: %d entr%s (%s), %d oracle(s), %s' % (
            name or 'the mutation', len(sel), 'y' if len(sel) == 1 else 'ies',
            ', '.join('%s %d' % (k, kinds.count(k)) for k in ('cmd', 'host', 'image')
                      if k in kinds) or 'none',
            len({times.oracle_name(m, preset) for _, m in sel}), t.text()))
    if len(groups) > 1:
        lines.append('mutate: estimate: %d spec(s), %d entries, %s' % (
            len(groups), whole.entries, whole.text()))
    return lines, whole


def span(low, high):
    """`LOW to HIGH`, the unit once when it is the same, one figure when they read the same."""
    a, b = duration(low), duration(high)
    if a == b:
        return a
    unit = b.split()[1]
    return '%s to %s' % (a.removesuffix(' ' + unit), b)


def duration(secs):
    """`secs` as `N s`, `N min` or `N.N h`."""
    if secs < 120:
        return '%d s' % round(secs)
    if secs < 7200:
        return '%d min' % round(secs / 60)
    return '%.1f h' % (secs / 3600)
