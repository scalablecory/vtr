"""How long the runs of `merge.py tests --run` will take, from what each build tree recorded: the
times of its build steps (ninja's log) and of its tests (ctest's record), as tools/ci/cost.py
prices a tier. It reads and builds nothing. What it cannot know it names: a tree that is not
configured, CMake files that changed since (ninja then lists no step), a test never timed."""
import functools
import glob
import os

import check
from ci import cost
from ci import run as tiers
import cmake_tests
import registry

OVER = 300  # seconds: the owner's limit of the inner tier (CLAUDE.md, "Build and test")
REGENERATES = '--regenerate-during-build'


class Tree:
    """One preset's build tree, asked for run after run: a step counts for the first of them."""

    def __init__(self, root, preset, jobs):
        self.bdir, self.jobs = os.path.join(root, 'build', preset), jobs
        self.seen, self.tests, self.why = set(), {}, None
        # What this preset never timed costs what the slowest other preset took for it.
        self.costs, here = {}, cost.test_costs(self.bdir)
        for other in glob.glob(os.path.join(glob.escape(root), 'build', '*')):
            for name, secs in cost.test_costs(other).items():
                self.costs[name] = max(secs, self.costs.get(name, 0))
        self.costs.update(here)
        if not os.path.isfile(os.path.join(self.bdir, 'build.ninja')):
            self.why = 'it is not configured here'
            return
        if cost.ninja_commands(self.bdir, ['build.ninja']):
            self.why = 'CMake files changed since it was configured'
            return
        self.prices = cost.tree_prices(self.bdir)
        for t in (tiers.listing(self.bdir, []) or {}).get('tests', ()):
            self.tests[t['name']] = (t.get('command') or [],
                                     {p['name']: p.get('value') for p in t.get('properties', ())})

    def targets(self, names):
        found = set()
        for n in names:
            needs = check.test_build_targets(*self.tests.get(n, ([], {})), self.bdir)
            if needs is None:
                return ['all']
            found |= needs
        return sorted(found)

    def run(self, names):
        """(seconds of the build, seconds of the tests) of a run of the tests `names`."""
        steps = [] if self.why else cost.ninja_commands(self.bdir, self.targets(names)) or []
        new = [s for s in dict.fromkeys(steps) if s not in self.seen]
        self.seen.update(new)
        build = self.prices.total(new) if new else 0
        return cost.wall(build, cost.test_seconds(names, self.costs), self.jobs)


def length(seconds):
    return '%.0f min' % (seconds / 60) if seconds >= 90 else '%.0f s' % seconds


def one_run(root, preset, names, jobs, others):
    """(seconds of the build, seconds of the tests, how many of them were never timed) of one run
    of the tests `names`, for `check.py test --dependents`. A test that this checkout never ran
    takes what the slowest of the checkouts `others` took for it on this preset."""
    tree, there = Tree(root, preset, jobs), {}
    for other in others:
        for name, secs in cost.test_costs(os.path.join(other, 'build', preset)).items():
            there[name] = max(secs, there.get(name, 0))
    tree.costs = {**there, **tree.costs}
    return *tree.run(sorted(names)), sum(n not in tree.costs for n in names)


def estimate(root, commands, jobs):
    """The lines that say how long `commands`, (preset, word, options, tests), will take."""
    presets, notes, late = {}, [], []
    for preset, word, _, chosen in commands:
        if preset not in presets:
            presets[preset] = [Tree(root, preset, jobs), 0, set()]
        entry = presets[preset]
        build, tests = entry[0].run(sorted(chosen))
        entry[1] += build + tests
        entry[2] |= chosen
        if build + tests > OVER:
            late.append('[note] over 5 minutes: %s %s, about %s (%d tests %s, their build %s)' % (
                preset, word, length(build + tests), len(chosen), length(tests), length(build)))
    if not presets:
        return []
    for preset, (tree, _, names) in presets.items():
        new = [n for n in names if n not in tree.costs]
        if tree.why:
            notes.append('[note] %s: %s, so its build is not in the estimate' % (preset, tree.why))
        if new:
            notes.append('[note] %s: %d of %d tests were never timed in this checkout, so it can '
                         'take much longer' % (preset, len(new), len(names)))
    return ['estimate: %s; side by side, the longest says when all are done' % ', '.join(
        '%s %s' % (p, length(e[1])) for p, e in presets.items()), *late, *notes]


# -- an application that changed

HOME = 'linux-asan'  # of the presets that ci.sh outer does not run, the one that finds most
APPLICATIONS = tuple(top + '/' for top in registry.APPLICATION_TOPS)
WITHOUT = ('long', 'quiet', 'interop-runner')  # as the tiers select on HOME (tools/ci/run.py)
LONG_ON = 'linux-clang'  # where the last line runs those labelled long: optimized


def labelled(root):
    """A function: the tests of a preset that an application's run leaves out. It reads the
    CMake files (2 s) once for each preset."""
    return functools.cache(lambda preset: {
        t for t, labels in cmake_tests.test_labels(preset, root).items()
        if set(labels) & set(WITHOUT)})


def application(name, runs, left_out):
    """(the preset that tests the application `name`, its options and tests there, or None; the
    lines that name the rest). `runs`: {preset: (options, tests)}, those with a test;
    `left_out`: labelled(root)."""
    home = HOME if HOME in runs else next(iter(runs))
    options, tests = runs[home]
    kept = tests - left_out(home)
    others = [p for p in runs if p != home]
    lines = []
    if others:
        lines.append('tools/check.py test -p %s %s --without %s' % (
            ','.join(others), ' '.join(runs[others[0]][0]), ','.join(WITHOUT)))
    if tests - kept:
        lines.append('tools/check.py test -p %s %s' % (
            LONG_ON if LONG_ON in runs else home, ','.join(sorted(tests - kept))))
    if lines:
        lines = ['[note] %s: an application, so only %d tests on %s. The rest, when the change '
                 'needs it:' % (name, len(kept), home), *('    ' + line for line in lines)]
    return (home, [*options, '--without', ','.join(WITHOUT)], kept) if kept else None, lines
