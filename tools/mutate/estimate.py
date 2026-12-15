"""`--list` and `--estimate`: what a run would do, without running it. Each selected entry's
oracle is put in one of three kinds, and a run's cost is guessed from them:

  cmd    a shell command (a tool's unit tests): no build
  host   a harness binary of a linux-* preset (a library's test, a twin): a rebuild of the
         mutated unit and the binary's link, then the run
  image  a script test or a test of a cross or kvm preset (a QEMU image, a netns lab): an
         image build, then a boot

The run time of a test is ctest's last measured average (build/PRESET's
Testing/Temporary/CTestCostData.txt) when there is one. The build times and the run time of
a test or command ctest never timed are the rough figures in COST below, not measurements:
the estimate says how a selection divides (forty twin entries against three image ones),
not when it ends."""
import os

# Seconds, rough: a mutant's rebuild (one unit, one link), a test or command never timed.
COST = {'build host': 30, 'build image': 120, 'run cmd': 10, 'run host': 5, 'run image': 60}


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
    {ctest name: sources, None for a script test}, or None when unreadable)."""
    if m.get('cmd'):
        return 'cmd'
    preset = m.get('preset') or preset
    if not preset.startswith('linux-'):
        return 'image'
    known = tests(preset) if tests else None
    names = [n for n in m.get('test', '').split(',') if n]
    if known is not None and any(known.get(n, ()) is None for n in names):
        return 'image'  # a script test: QEMU, a netns lab
    return 'host'


def entry_cost(m, preset, tests, costs):
    """(kind, seconds) of one mutant: its build, then its oracle's run."""
    k = kind(m, preset, tests)
    if k == 'cmd':
        return k, COST['run cmd']
    p = m.get('preset') or preset
    timed = costs(p)
    run = sum(timed.get(n, COST['run ' + k]) for n in m['test'].split(',') if n)
    return k, COST['build ' + k] + run


def summary(groups, preset, tests, root):
    """Lines of --estimate: per spec, its selected entries by kind and a rough cost (each
    distinct oracle's baseline once, then every mutant), then the total."""
    cache = {}

    def costs(p):
        if p not in cache:
            cache[p] = ctest_costs(root, p)
        return cache[p]
    lines, total_n, total_s = [], 0, 0.0
    for name, sel in groups:
        kinds, secs, oracles = {}, 0.0, {}
        for _, m in sel:
            k, s = entry_cost(m, preset, tests, costs)
            kinds[k] = kinds.get(k, 0) + 1
            secs += s
            key = m.get('cmd') or (m.get('test'), m.get('filter'), m.get('preset') or preset)
            oracles[key] = s
        secs += sum(oracles.values())  # the baseline
        total_n += len(sel)
        total_s += secs
        lines.append('mutate: %s: %d entr%s (%s), %d oracle(s), ~%s' % (
            name or 'the mutation', len(sel), 'y' if len(sel) == 1 else 'ies',
            ', '.join('%s %d' % (k, kinds[k]) for k in ('cmd', 'host', 'image') if k in kinds)
            or 'none', len(oracles), duration(secs)))
    if len(groups) > 1:
        lines.append('mutate: estimate: %d spec(s), %d entries, ~%s (rough: tools/mutate/'
                     'estimate.py)' % (len(groups), total_n, duration(total_s)))
    return lines


def duration(secs):
    """`secs` as `N s`, `N min` or `N.N h`."""
    if secs < 120:
        return '%d s' % round(secs)
    if secs < 7200:
        return '%d min' % round(secs / 60)
    return '%.1f h' % (secs / 3600)
