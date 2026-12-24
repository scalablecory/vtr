#!/usr/bin/env python3
"""What a build and a test run will cost, predicted from what the tree last recorded, so
a tier can choose work that fits its budget (tools/ci/run.py, `linux-gcc-dependents`)
and the last line's worst case can be estimated without running it.

  tools/ci/cost.py estimate [--root DIR] [PRESET ...]
                                           for each configured preset (else every preset
                                           of the last line): the CPU seconds of a cold
                                           build of what its last-line stage builds, the
                                           build's and the selected tests' predicted wall
                                           seconds on this machine's jobs, and the sum

Builds: ninja's log (`<tree>/.ninja_log`, v5) keeps each command's last duration under
the command's 64-bit MurmurHash, ninja's own (`murmur64a`), so the commands ninja would
run (`ninja -n -v`, or every command of a cold build: `ninja -t commands`) are priced
exactly. A compile that took under CACHE_HIT seconds was a ccache hit, and its cold cost
is unknown: it and a command the log never saw cost the mean of the tree's real compiles
(of its other commands, for a link or a script). The sum over JOBS is the wall time:
a cold linux-gcc build of 2,218 commands predicted 1,754 s here, and took 1,589 s
(plan/tools.md E28). Tests: ctest's own record of each test's mean seconds
(`<tree>/Testing/Temporary/CTestCostData.txt`); one it has none for costs the median.
A test run lasts its sum over the jobs, or its longest test when that is longer.
Reads only; builds and runs nothing."""
import os
import re
import statistics
import subprocess
import sys

MASK = (1 << 64) - 1
MULT = 0xc6a4a7935bd1e995
SEED = 0xDECAFBADDECAFBAD
CACHE_HIT = 0.2  # a compile this short came from ccache (a real one takes over 0.5 s)
JOBS = 8  # CMakePresets.json's test jobs; the build's are ninja's default on 8 threads
STEP = re.compile(r'^\[\d+/\d+\] (.*)$')


def murmur64a(data):
    """ninja's hash of a command (src/build_log.cc), as its log writes it in hex."""
    h = (SEED ^ (len(data) * MULT)) & MASK
    whole = len(data) // 8 * 8
    for i in range(0, whole, 8):
        k = (int.from_bytes(data[i:i + 8], 'little') * MULT) & MASK
        k ^= k >> 47
        h ^= (k * MULT) & MASK
        h = (h * MULT) & MASK
    rest = data[whole:]
    if rest:
        h ^= int.from_bytes(rest, 'little')
        h = (h * MULT) & MASK
    h ^= h >> 47
    h = (h * MULT) & MASK
    return h ^ (h >> 47)


def is_compile(command):
    return ' -c ' in command


def read_log(text):
    """{command hash: seconds} of a .ninja_log's text; a later line wins."""
    times = {}
    for line in text.splitlines():
        f = line.split('\t')
        if len(f) == 5:
            try:
                times[int(f[4], 16)] = (int(f[1]) - int(f[0])) / 1000
            except ValueError:
                continue
    return times


SOURCE = re.compile(r' -c (\S+)')
RATIO_SAMPLES = 10  # sources timed in both trees before their ratio is believed


def source_of(command):
    m = SOURCE.search(command)
    return m.group(1) if m else None


class Prices:
    """The seconds of a command from a tree's log. A compile the log has no real time
    for (a ccache hit, a command never run) costs the same source's real time in a
    REFERENCE tree ({source: seconds}) times the median ratio of the sources both timed,
    when RATIO_SAMPLES did; else the mean of this tree's real compiles. Another command
    unseen costs the mean of this tree's other commands."""

    def __init__(self, times, commands=(), reference=None):
        self.times = times
        known = [(c, times[murmur64a(c.encode())]) for c in commands
                 if murmur64a(c.encode()) in times]
        real = [(c, s) for c, s in known if is_compile(c) and s >= CACHE_HIT]
        other = [s for c, s in known if not is_compile(c)]
        self.compile = statistics.fmean(s for _, s in real) if real else 10.0
        self.other = statistics.fmean(other) if other else 1.0
        self.reference, self.ratio = reference or {}, None
        pairs = [s / self.reference[source_of(c)] for c, s in real
                 if self.reference.get(source_of(c))]
        if len(pairs) >= RATIO_SAMPLES:
            self.ratio = statistics.median(pairs)
        self.unseen = 0  # compiles priced without a time of their own, by total()

    def of(self, command):
        s = self.times.get(murmur64a(command.encode()))
        if not is_compile(command):
            return s if s is not None else self.other
        if s is not None and s >= CACHE_HIT:
            return s
        self.unseen += 1
        ref = self.reference.get(source_of(command))
        return ref * self.ratio if ref and self.ratio else self.compile

    def total(self, commands):
        return sum(self.of(c) for c in commands)

    def real_compiles(self, commands):
        """{source: seconds} of COMMANDS' compiles this log timed for real: a reference."""
        out = {}
        for c in commands:
            s = self.times.get(murmur64a(c.encode()))
            if is_compile(c) and s is not None and s >= CACHE_HIT and source_of(c):
                out[source_of(c)] = max(s, out.get(source_of(c), 0))
        return out


def tree_prices(bdir, reference=None):
    """Prices of the tree BDIR, its means taken over every command of its build."""
    try:
        with open(os.path.join(bdir, '.ninja_log'), errors='replace') as f:
            times = read_log(f.read())
    except OSError:
        times = {}
    return Prices(times, ninja_commands(bdir, ['all'], cold=True) or (), reference)


def ninja_commands(bdir, targets, cold=False):
    """The commands building TARGETS runs: those ninja would run now, or with COLD every
    one of them (a tree built from nothing). None when ninja fails."""
    if not targets:
        return []
    cmd = ['ninja', '-C', bdir] + (['-t', 'commands'] if cold else ['-n', '-v'])
    p = subprocess.run(cmd + list(targets), capture_output=True, text=True, errors='replace')
    if p.returncode:
        return None
    if cold:
        return [l for l in p.stdout.splitlines() if l.strip()]
    return [m.group(1) for m in map(STEP.match, p.stdout.splitlines()) if m]


def read_test_costs(text):
    """{test: mean seconds} of a CTestCostData.txt's text (`name runs mean` lines, up to
    the `---` before the failed tests)."""
    costs = {}
    for line in text.splitlines():
        if line.startswith('---'):
            break
        f = line.split()
        if len(f) == 3:
            try:
                costs[f[0]] = float(f[2])
            except ValueError:
                continue
    return costs


def test_costs(bdir):
    try:
        with open(os.path.join(bdir, 'Testing', 'Temporary', 'CTestCostData.txt')) as f:
            return read_test_costs(f.read())
    except OSError:
        return {}


def test_seconds(names, costs):
    """[seconds] of each test of NAMES, at the median of COSTS when it has none."""
    default = statistics.median(costs.values()) if costs else 2.0
    return [costs.get(n, default) for n in names]


def wall(build_cpu, tests, jobs=JOBS):
    """(build, tests) wall seconds: the build's CPU seconds over the jobs; the tests' sum
    over the jobs, or the longest when longer."""
    return build_cpu / jobs, max(sum(tests) / jobs, max(tests, default=0))


def estimate(presets, root, out=sys.stdout):
    """`estimate`: prints a row per configured preset, returns the summed wall seconds."""
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    from ci import run  # noqa: E402
    total = 0
    out.write('%-20s %8s %8s %8s %8s %6s  %s\n' % ('preset', 'cpu-s', 'build-s', 'tests',
                                                   'test-s', 'sum-s', 'compiles not timed'))
    gcc = os.path.join(root, 'build', 'linux-gcc')
    reference = tree_prices(gcc).real_compiles(ninja_commands(gcc, ['all'], cold=True) or [])
    for preset in presets:
        bdir = os.path.join(root, 'build', preset)
        if not os.path.exists(os.path.join(bdir, 'build.ninja')):
            out.write('%-20s not configured\n' % preset)
            continue
        select = run.selection(preset) if preset != 'linux-fuzz' else None
        if select is None or preset in run.WHOLE_TREE:
            targets = ['all']
        else:
            found = run.selected_targets(bdir, select)
            targets = found[0] if found else []
        prices = tree_prices(bdir, None if bdir == gcc else reference)
        cpu = prices.total(ninja_commands(bdir, targets, cold=True) or [])
        names = run.listed_tests(bdir, select) if select is not None else []
        b, t = wall(cpu, test_seconds(names, test_costs(bdir)))
        total += b + t
        how = '%d, at gcc\'s times x %.2f' % (prices.unseen, prices.ratio) if prices.ratio \
            else '%d, at the mean %.1f s' % (prices.unseen, prices.compile)
        out.write('%-20s %8.0f %8.0f %8d %8.0f %6.0f  %s\n' % (preset, cpu, b, len(names), t,
                                                             b + t, how))
    out.write('total %.0f s\n' % total)
    return total


def main(argv):
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    if argv[1:2] == ['--root'] or argv[2:3] == ['--root']:
        i = argv.index('--root')
        if i + 1 >= len(argv):
            print(__doc__)
            return 2
        root = argv[i + 1]
        argv = argv[:i] + argv[i + 2:]
    if not argv or argv[0] != 'estimate' or any(a.startswith('-') for a in argv[1:]):
        print(__doc__)
        return 2
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    from ci import run  # noqa: E402
    presets = argv[1:] or [p for p in run.LAST_LINE if p in dict(run.PRESETS)] + ['linux-fuzz']
    estimate(presets, root)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
