"""What each picked item costs, build included, and what fits a sample's budget (Packer;
sampler.py says in which order). The prices are tools/ci/cost.py's (ninja's log) and the
prediction tools/ci/dependents.py's `predict`, as the outer tier's dependents stage prices
build plus test: a build step that several picks share counts once.

An item's work is (steps, run seconds):
  steps        the build commands of its targets that ninja would run now (`ninja -n`),
               found per target through graph.py's edges and `ninja -t commands -s`; in
               a preset with no build tree, `configure PRESET` once and the cold commands
               of the same targets in linux-gcc's tree (their prices there)
  run seconds  a test's: its median recorded time, else ctest's mean (CTestCostData),
               else the median of the preset's tests
A mutation entry runs one after another, so its parts are steps priced at their seconds
times the jobs (the build's sum is divided by them): its oracle's baseline once for all
entries of that oracle (`baseline ...`, with the oracle's build steps), one mutate.py
start per spec (`mutate SPEC`), and its own compile check and mutant (`mutant KEY`), from
mutate's recorded times (tools/mutate/estimate.py's Costs), else its history."""
import os
import subprocess
import sys

TOOLS = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)
from ci import cost, dependents  # noqa: E402

CONFIGURE = 60.0  # seconds of a configure never timed (linux-gcc's took 40 to 70 here)
COLD_TARGET = 60.0  # seconds of a target's build where no tree has its commands
CHUNK = 3000  # outputs a `ninja -t commands -s` is given at once


def edge_commands(build_dir, edges):
    """{id(edge): its command} for the non-phony `edges`; {} when ninja cannot tell."""
    edges = [e for e in edges if e.rule != 'phony']
    out = {}
    for i in range(0, len(edges), CHUNK):
        part = edges[i:i + CHUNK]
        try:
            p = subprocess.run(['ninja', '-C', build_dir, '-t', 'commands', '-s'] +
                               [e.outputs[0] for e in part], capture_output=True, text=True,
                               errors='replace')
        except OSError:
            return {}
        lines = [l for l in p.stdout.split('\n') if l.strip()]
        if p.returncode or len(lines) != len(part):
            return {}
        out.update((id(e), c) for e, c in zip(part, lines))
    return out


class Builds:
    """The build steps of targets in one preset's tree, and their prices. `tests` is the
    preset's fingerprint.Tests. In a tree that is not configured, `reference` (linux-gcc's
    Builds) gives the cold commands."""

    def __init__(self, tests, reference=None, dirty=None, prices=None):
        self.tests, self.preset = tests, tests.preset
        self.reference = reference
        self.configured = tests.configured
        self._dirty, self.prices, self._commands = dirty, prices, None
        self._of = {}

    def dirty(self):
        if self._dirty is None:
            self._dirty = set(cost.ninja_commands(self.tests.build_dir, ['all']) or [])
        return self._dirty

    def price_table(self):
        if self.prices is None:
            self.prices = cost.tree_prices(self.tests.build_dir)
        return self.prices

    def commands(self, edges):
        if self._commands is None:
            self._commands = {}
        todo = [e for e in edges if id(e) not in self._commands and e.rule != 'phony']
        if todo:
            got = edge_commands(self.tests.build_dir, todo)
            for e in todo:
                self._commands[id(e)] = got.get(id(e))
        return [self._commands.get(id(e)) for e in edges if e.rule != 'phony']

    def steps(self, targets, cold=False):
        """{step: seconds} that building `targets` (names; None: the whole tree) needs."""
        key = (tuple(sorted(targets)) if targets is not None else None, cold)
        if key in self._of:
            return self._of[key]
        if not self.configured:
            out = {'configure %s' % self.preset: CONFIGURE * cost.JOBS}
            ref = self.reference
            for t in sorted(targets) if targets is not None else ['all']:
                got = ref.steps([t], cold=True) if ref is not None and ref.configured else None
                if got:
                    out.update(('%s: %s' % (self.preset, c), s) for c, s in got.items())
                else:
                    out['%s: build %s' % (self.preset, t)] = COLD_TARGET * cost.JOBS
            self._of[key] = out
            return out
        graph, edges = self.tests.graph(), []
        for t in sorted(targets) if targets is not None else ['all']:
            got = graph.inputs(t)
            if got is not None:
                edges += got[3]
        prices, dirty, out = self.price_table(), None if cold else self.dirty(), {}
        for c in self.commands(edges):
            if c is not None and (cold or c in dirty):
                out[c] = prices.of(c)
        self._of[key] = out
        return out


def run_seconds(median, ctest_mean, preset_median):
    for v in (median, ctest_mean, preset_median):
        if v is not None:
            return max(float(v), 0.05)
    return 2.0


def floors(work, jobs=cost.JOBS):
    """{key: the least an item adds to any prediction}: the steps no other item of WORK
    has, which it builds whatever else is taken."""
    count = {}
    for steps, _ in work.values():
        for s in steps:
            count[s] = count.get(s, 0) + 1
    return {k: dependents.MARGIN * sum(p for s, p in steps.items() if count[s] == 1) / jobs
            for k, (steps, _) in work.items()}


class Packer:
    """What a sample holds, taken one item at a time: WORK[key] = ({step: seconds}, [run
    seconds]). Its prediction is dependents.predict's, with the round's fixed cost, kept
    as running sums so that each trial costs the item's own steps."""

    def __init__(self, work, jobs=cost.JOBS, floors=None):
        self.work, self.jobs, self.floors = work, jobs, floors or {}
        self.steps, self.build, self.tsum, self.tmax, self.keys = set(), 0.0, 0.0, 0.0, []

    def with_(self, key):
        """The predicted wall seconds of what it holds and `key`, the round included."""
        steps, secs = self.work[key]
        build = self.build + sum(p for s, p in steps.items() if s not in self.steps)
        run = max((self.tsum + sum(secs)) / self.jobs, max(self.tmax, max(secs, default=0)))
        return dependents.ROUND + dependents.MARGIN * (build / self.jobs + run)

    def used(self):
        if not self.keys:
            return 0.0
        return dependents.ROUND + dependents.MARGIN * (
            self.build / self.jobs + max(self.tsum / self.jobs, self.tmax))

    def room(self, limit):
        """What `limit` leaves for the next item's own work: the round's cost counts as
        used before the first."""
        return limit - (self.used() if self.keys else dependents.ROUND)

    def take(self, key):
        steps, secs = self.work[key]
        self.build += sum(p for s, p in steps.items() if s not in self.steps)
        self.steps.update(steps)
        self.tsum += sum(secs)
        self.tmax = max(self.tmax, max(secs, default=0))
        self.keys.append(key)

    def fits(self, key, limit):
        """Takes `key` when what it holds with it is predicted to fit in `limit` seconds;
        an item with nothing to do is never taken."""
        if self.room(limit) < self.floors.get(key, 0.0):
            return False  # its own steps alone do not fit
        steps, secs = self.work[key]
        if (not steps and not secs) or self.with_(key) > limit:
            return False
        self.take(key)
        return True


def predicted(keys, work, jobs=cost.JOBS):
    """The predicted wall seconds of `keys` together, without the round's fixed cost."""
    steps, secs, prices = set(), [], {}
    for k in keys:
        s, t = work[k]
        steps |= set(s)
        prices.update(s)
        secs += list(t)
    return dependents.predict(steps, secs, prices, jobs)


def alone(key, work, jobs=cost.JOBS):
    """What the item costs by itself, its round's fixed cost included."""
    return dependents.ROUND + predicted([key], work, jobs)
