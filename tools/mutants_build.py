#!/usr/bin/env python3
"""Do the mutants of the mutation entries that were added or edited since REV build?

    tools/mutants_build.py [REV] [--of SPEC...] [--seconds S] [-j N]

An entry whose mutant does not compile proves nothing, and only a run says so. This compiles the
mutant of each entry that is not in its spec at REV (HEAD) and that no run has judged, a header's
in a unit that includes it, as the first step of `tools/mutate.py` does. While a merge is not
committed, the entries that it brings are left alone; `--of` looks at these specs only. No oracle
runs, and no file of the checkout changes: each compiler alone finds the mutant at the file's path.

It ends after S seconds (30). An entry that it did not reach, and one that nothing here compiles (a
preset that is not configured), is named in a [note]: that one is not known to build.

Exit: 0 none is known to be broken, 1 one does not build."""
import argparse
import collections
import functools
import os
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import merge_base  # noqa: E402
from mutate import apply  # noqa: E402
from mutate import compile as compile_  # noqa: E402
from mutate import spec as specs  # noqa: E402
from mutate import unproven  # noqa: E402

LATE = 'its compile timed out'  # as compile.Check says it of one that had begun
BUILT = ('killed', 'expected', 'survived', 'unexpected')  # verdicts of a mutant that ran


def check(root, rev, seconds=30, jobs=compile_.JOBS, of=None):
    """({(spec, index): why its mutant does not build}, {(spec, index): why it is not known}, how
    many were looked at), of all specs or of those named in `of`."""
    entries = {(spec, i): m for spec, i, m in unproven.branch_entries(root, rev)
               if of is None or spec in of}
    if merge_base.merging(root):  # what the merge brings is not this commit's
        ours = {(spec, i) for spec, i, _ in unproven.branch_entries(root, 'MERGE_HEAD')}
        entries = {at: m for at, m in entries.items() if at in ours}
    new = [(spec, i) for spec, i, verdict in unproven.unproven(root, rev)[0]
           if verdict not in BUILT and (spec, i) in entries]
    return *build(root, {at: entries[at] for at in new}, seconds, jobs), len(new)


def build(root, entries, seconds, jobs):
    """({key: why its mutant does not build}, {key: why it is not known}) of `entries`, {key:
    entry}, whose mutants are compiled in this order until the time is over."""
    broken, unknown, tree, dbs = {}, {}, apply.Tree(root), {}
    if not entries:
        return broken, unknown

    def db_of(m):
        preset = m.get('preset') or specs.DEFAULT_PRESET
        if preset not in dbs:
            dbs[preset] = compile_.CompileDb(os.path.join(root, 'build', preset))
        return dbs[preset]

    @functools.cache
    def alone(path, preset, test):
        """Whether the file as it is builds, 'unchecked' when that is not known."""
        return compile_.compile_check(path, db_of({'preset': preset}), test, root, pool)[0]

    def judge(at, one):
        got, why = one.verdict(root)
        m = entries[at]
        if got == 'invalid' and not m['file'].endswith('.py'):
            # Where the file itself does not build either, the mutant is not to blame.
            got = {'built': 'invalid'}.get(alone(
                apply.entry_path(m, root)[1], m.get('preset'), m.get('test')), 'unchecked')
            why = why if got == 'invalid' else 'its file does not build unchanged either'
        if got == 'invalid':
            broken[at] = why
        elif got == 'unchecked':
            unknown[at] = why
    os.makedirs(tree.save, exist_ok=True)
    until = time.monotonic() + seconds
    with tempfile.TemporaryDirectory(dir=tree.save, prefix='compile.') as d, \
            compile_.Pool(d, jobs, until) as pool:
        begun = collections.deque()
        for at, m in entries.items():
            if time.monotonic() > until:  # finding a unit takes time too, and there may be many
                unknown[at] = LATE
                continue
            source, why = apply.mutant_of(m, root)
            if source is None:
                broken[at] = why
            elif not m['file'].endswith('.py') and not pool.side:
                unknown[at] = 'a mutant cannot be shown to one compiler alone here'
            else:
                mutant = pool.name()
                with open(mutant, 'wb') as f:
                    f.write(source)
                begun.append((at, compile_.Check(apply.entry_path(m, root)[1], source, db_of(m),
                                                 m.get('test'), pool, mutant)))
            if len(begun) > 4 * jobs:
                judge(*begun.popleft())
        for one in begun:
            judge(*one)
    return broken, unknown


def tell(broken, unknown, entries=None):
    """A line for each of `broken`, with its why where `entries` has it, and one for those of a
    spec that are `unknown` for one reason."""
    for (spec, i), why in broken.items():
        print('[INVALID] %s#%d: %s%s' % (spec, i, why, '' if entries is None else '; its why: %s'
                                         % entries[spec, i].get('why')))
    by = {}
    for (spec, i), why in unknown.items():
        by.setdefault((spec, why), []).append(i)
    for (spec, why), indices in by.items():
        print('[note] not known to build: %s: %s (%s)' % (spec, specs.ranges(indices), why))


def main(argv=None, root=ROOT):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('rev', nargs='?', default='HEAD')
    ap.add_argument('--of', nargs='*', metavar='SPEC')
    ap.add_argument('--seconds', type=float, default=30)
    ap.add_argument('-j', '--jobs', type=int, default=compile_.JOBS)
    a = ap.parse_args(argv)
    broken, unknown, count = check(root, a.rev, a.seconds, max(1, a.jobs), a.of)
    tell(broken, unknown)
    print('mutants_build: %d new, %d built, %d did not, %d not known' % (
        count, count - len(broken) - len(unknown), len(broken), len(unknown)))
    return 1 if broken else 0


if __name__ == '__main__':
    sys.exit(main())
