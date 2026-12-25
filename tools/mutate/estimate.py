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
  2. else what other cases of the same test took;
  3. else the middle half of what other oracles of its kind took, widened to GUESS while
     those are few (four oracles of small libraries said 11 to 61 s for 15 of exFAT's, which
     took 73 s; tools.md A35);
  4. else GUESS below.

A compile check is taken likewise from the same file, then its component's, then those of its
language. The high ends grow with the machine's load. To that comes once what the tool itself takes:
its start, the reading of specs, CMake files and history, the digests of proven.py and the restores.
It is what earlier runs took beyond their oracles, or GUESS.

A baseline in a built tree rebuilds the unit that the last mutant left, so that much of a
measured build is in the range. The rest is not: it can be an hour in a new tree, so it is
given apart ("first builds up to")."""
import os

from . import times
from .units import C_FAMILY

# (low, high) seconds, for what was never timed. The low ends are near the quickest seen (a
# header-only test's mutant 0.4 s, a small image's 2.1 s): a run is refused by them. Whole
# runs of library tests took 3 to 8 s per entry (tools.md A5), and up to 14 s beside other
# builds (A35).
GUESS = {'mutant cmd': (0.3, 10), 'mutant host': (0.5, 20), 'mutant image': (2, 180),
         'run cmd': (0.3, 10), 'run host': (0.2, 5), 'run image': (1, 60),
         'build cmd': (0, 0), 'build host': (0, 30), 'build image': (0, 120),
         'compile c': (0.1, 5), 'compile py': (0, 0.1), 'compile other': (0, 0),
         'tool': (1, 15)}
# A measured time holds for another run within these factors: the machine is shared.
SPREAD = (0.8, 1.3)
# Fewer timed oracles of a kind than ENOUGH say nothing about the kind; fewer than MANY are
# likely of one library, so GUESS bounds the range too.
ENOUGH, MANY = 3, 12
# At a load of the machine's thread count, a run may take 1 + CROWDED times as long: an
# oracle of 16 s took 41 s at a load of 21 on 32 threads (tools.md A35).
CROWDED = 1.5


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


def pooled(times_, guess):
    """The range that the recorded lists `times_` of like things give, or None with too few."""
    means = [sum(v) / len(v) for v in times_ if v]
    if len(means) < ENOUGH:
        return None
    low, high = middle(means)
    return (low, high) if len(means) >= MANY else (min(low, guess[0]), max(high, guess[1]))


def spread(times_):
    """The range of the recorded seconds `times_` for one more run."""
    return min(times_) * SPREAD[0], max(times_) * SPREAD[1]


def language(path):
    return 'py' if path.endswith('.py') else 'c' if path.endswith(C_FAMILY) else 'other'


class Costs:
    """Ranges from the recorded times `known` (times.known) of the tree at `root`."""

    def __init__(self, known, preset, tests, root):
        self.known, self.preset, self.tests, self.root = known, preset, tests, root
        self.kinds, self.ctest = {}, {}

    def of_kind(self, part, k):
        """The range of the timed oracles of kind `k`, or None with too few."""
        if (part, k) not in self.kinds:
            self.kinds[part, k] = pooled(
                [v for key, v in self.known[part].items() if self.known['kind'].get(key) == k],
                GUESS['%s %s' % (part, k)])
        return self.kinds[part, k]

    def of_test(self, part, m):
        """The range of the other cases of the entry's test, or None."""
        name = times.oracle_name(dict(m, filter=''), self.preset)
        found = [] if m.get('cmd') else [s for key, v in self.known[part].items()
                                         if key.startswith(name) for s in v]
        return spread(found) if found else None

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
            return spread(own), 'measured'
        case = self.of_test(part, m)
        if case:
            return case, 'similar'
        k = kind(m, self.preset, self.tests)
        like = self.of_kind(part, k)
        low, high = like or GUESS['%s %s' % (part, k)]
        t = self.ctest_time(m) if part != 'build' else 0
        if t:
            high = max(high, low + t * SPREAD[1])
            if not m.get('filter'):  # one case takes less than the test's whole run
                low = max(low, t * SPREAD[0])
        return (low, high), 'similar' if like else 'guessed'

    def rebuild(self, m):
        """((low, high), seconds above it) of the build in the baseline: the range is that of
        one unit, no more than the mutant that compiles it takes. Nothing is in the range
        while either was never timed."""
        (low, high), basis = self.range('build', m)
        (_, unit), mutant = self.range('mutant', m)
        if basis != 'measured' or mutant != 'measured':
            return (0, 0), high
        return (low if low <= unit else 0, min(high, unit)), max(0, high - unit)

    def tool(self, muts, since):
        own = self.known['tool'].get(times.tool_name(muts, self.preset, since))
        return spread(own) if own else GUESS['tool']

    def compile(self, m):
        own = self.known['compile'].get(times.compile_name(m, self.preset))
        if own:
            return spread(own)
        kin, k = {}, language(m['file'])
        for key, v in self.known['compile'].items():
            preset, path = key.split(' ', 1)
            if language(path) == k:
                kin[preset, path] = v

        def near(path):  # libraries/AREA/NAME, or as much of another directory
            return os.path.dirname(os.path.normpath(path)).split('/')[:3]
        close = [s for (preset, path), v in kin.items() for s in v
                 if preset == (m.get('preset') or self.preset) and near(path) == near(m['file'])]
        guess = GUESS['compile ' + k]
        return spread(close) if close else pooled(kin.values(), guess) or guess


class Total:
    """The low and high seconds of a selection, its first builds, and what they rest on.
    `likely` is what it takes at least by all that is known: the middle of what was measured
    and the low end of the rest, whose high end can be several times too high. The load is
    not in it: it changes within a run."""

    def __init__(self, load=0):
        self.entries, self.low, self.high, self.builds = 0, 0.0, 0.0, 0.0
        self.likely = 0.0
        self.load, self.slower = load, 1 + CROWDED * load / (os.cpu_count() or 1)
        self.basis = {'measured': 0, 'similar': 0, 'guessed': 0}

    def add(self, r, basis=None):
        self.low, self.high = self.low + r[0], self.high + r[1]
        self.likely += sum(r) / 2 if basis == 'measured' else r[0]

    def merge(self, other):
        self.entries += other.entries
        self.low, self.high = self.low + other.low, self.high + other.high
        self.likely += other.likely
        self.builds += other.builds
        for b, n in other.basis.items():
            self.basis[b] += n

    def text(self):
        """`4 to 9 min (80 of 90 entries measured, 10 guessed)`; `at a load of 21` when that
        makes the high end more than half as long again."""
        out = span(self.low, self.high * self.slower)
        if self.builds >= 60:
            out += ', first builds up to %s more' % duration(self.builds * self.slower)
        n = self.basis
        if not self.entries:
            return out
        if self.slower >= 1.5:
            out += ' at a load of %.0f' % self.load
        if n['measured'] == self.entries:
            return out + ' (measured)'
        parts = ['%d of %d entries measured' % (n['measured'], self.entries)]
        if n['similar']:
            parts.append('%d from similar ones' % n['similar'])
        if n['guessed']:
            parts.append('%d guessed' % n['guessed'])
        return out + ' (%s)' % ', '.join(parts)


def total(sel, costs, seen, baseline=True, load=0):
    """The Total of a spec's selected entries. `seen` holds the oracles an earlier spec's
    baseline ran, which are not run again. `baseline` False: --no-baseline."""
    t = Total(load)
    for _, m in sel:
        t.entries += 1
        t.add(costs.compile(m))
        r, basis = costs.range('mutant', m)
        t.add(r, basis)
        t.basis[basis] += 1
        key = times.oracle_name(m, costs.preset)
        if key in seen or not baseline:
            continue
        seen.add(key)
        t.add(*costs.range('run', m))
        built, more = costs.rebuild(m)
        t.add(built)
        # The cases of one test share its binary, built once.
        binary = 'built ' + times.oracle_name(dict(m, filter=''), costs.preset)
        t.builds += more if binary not in seen else 0
        seen.add(binary)
    return t


def summary(groups, preset, tests, tree, baseline=True, since=None, load=None):
    """(the lines of --estimate: per spec its selected entries by kind and their cost, then
    with several specs the whole, the tool's own part included; the whole's Total). `since`:
    --since chose the entries. `load`: the machine's, by default its 1-minute average."""
    costs = Costs(times.known(tree), preset, tests, tree.root)
    load = os.getloadavg()[0] if load is None else load
    lines, whole, seen = [], Total(load), set()
    muts = [m for _, sel in groups for _, m in sel]
    own = costs.tool(muts, since) if muts else (0, 0)
    whole.add(own)
    for name, sel in groups:
        t = total(sel, costs, seen, baseline, load)
        whole.merge(t)
        if len(groups) == 1:
            t.add(own)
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


def part(groups, preset, tests, tree, limit, baseline=True, since=None, load=None):
    """(the first of `groups` that fit in `limit` seconds whole, the first entries of the next
    one that still do), by the middle of the range at the machine's load: so a run of either
    is not refused for its `likely` seconds."""
    costs = Costs(times.known(tree), preset, tests, tree.root)
    used, seen = Total(os.getloadavg()[0] if load is None else load), set()
    used.add(costs.tool([m for _, sel in groups for _, m in sel], since))
    for n, (_, sel) in enumerate(groups):
        for i, entry in enumerate(sel):
            used.merge(total([entry], costs, seen, baseline))
            if used.low + used.high * used.slower > 2 * limit:
                return groups[:n], sel[:i]
    return groups, []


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
