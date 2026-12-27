"""`mutate.py --unproven [--spec F]`: the mutation entries without a verdict that proves them at the
code as it is, over all tracked specs or the named ones. Runs and builds nothing.

What ran is read from the record of runs that this checkout shares with its worktrees
(tools/ci/history/store.py), and whether that was at this code from its fingerprints, which need no
build. An entry's key is its own text: one whose "file", "from" or test was edited, as by a move,
has not run until it runs again. In this order:

  no pass      the last verdict was a survivor, a mutant that did not build or a hang
  never ran    no run on this machine is in the record, or its oracle always skipped
  other code   it passed, at another state of the code, or it cannot be told at which (the
               build folder of its preset is not configured here)"""
import collections
import datetime
import json
import os
import sys

from . import spec as specs

NO_PASS, NEVER, OTHER, PROVEN = 'no pass', 'never ran', 'other code', 'proven'
SHOWN = 20  # specs named without --spec, those with the most entries first


def state(facts):
    """Which of the four a score.Facts is."""
    if facts.failed_last:
        return NO_PASS
    if not facts.passes:
        return NEVER
    return PROVEN if facts.at_current else OTHER


def judged(root, spec_list, db):
    """[(spec, index, state, the last verdict or None)] of every entry, each at its preset."""
    from ci.history import history  # it imports this package
    out, default = [], specs.DEFAULT_PRESET
    named = {m.get('preset') for spec in spec_list for m in json.loads(
        specs.read_text(os.path.join(root, spec)))}
    for preset in sorted((named | {default}) - {None}):
        h = history.History(root, db, preset, specs=spec_list)
        # History takes an entry that names no preset at whatever its own is.
        items = [it for it in h.entries() if (it.entry.get('preset') or default) == preset]
        h.resolve()
        h.current(items)
        h.facts(items)
        out += [(it.spec, it.index, state(it.facts),
                 it.facts.last and it.facts.last['outcome']) for it in items]
    return sorted(out)


def told(entries, since, whole, out):
    """Prints `entries` (judged's); `whole`: every spec was asked for, so only the entries that
    did not pass have their indices, and the SHOWN specs with the most others their counts."""
    by, count = collections.defaultdict(list), collections.Counter()
    for spec, index, what, verdict in entries:
        count[what] += 1
        if what != PROVEN:
            by[what, spec, verdict if what == NO_PASS else None].append(index)
    for (what, spec, verdict), indices in sorted(
            by.items(), key=lambda kv: ((NO_PASS, NEVER, OTHER).index(kv[0][0]), kv[0][1])):
        if what == NO_PASS or not whole:
            out.write('%s: %s: %s\n' % (spec, specs.ranges(indices), verdict or what))
    if whole:
        left = collections.defaultdict(collections.Counter)
        for spec, _, what, _ in entries:
            left[spec]['all'] += 1
            left[spec][what] += 1
        most = sorted((s for s in left if left[s][NEVER] + left[s][OTHER]),
                      key=lambda s: (-left[s][NEVER] - left[s][OTHER], s))
        for s in most[:SHOWN]:
            out.write('%s: of %d entries %d never ran, %d at other code\n' % (
                s, left[s]['all'], left[s][NEVER], left[s][OTHER]))
        if most[SHOWN:]:
            out.write('(%d more specs; --spec F --unproven names the entries of one)\n' % len(
                most[SHOWN:]))
    bad = len(entries) - count[PROVEN]
    out.write('mutate: %d of %d entries have no verdict that proves them at this code: the last '
              'was no pass %d, never ran %d, passed at other code %d (by the runs of this '
              'machine%s)\n' % (bad, len(entries), count[NO_PASS], count[NEVER], count[OTHER],
                                since))


def main(root, spec_list, out=None):
    """The exit status: 0, or 2 when there is no record to read."""
    from ci.history import store
    out = out or sys.stdout
    path = store.default_path(root)
    try:
        if path is None:
            raise store.Broken('%s is in no git repository' % root)
        db = store.connect(path)
        first = db.execute("SELECT MIN(at) FROM results WHERE kind='mutation'").fetchone()[0]
        since = ' since %s' % datetime.date.fromtimestamp(first) if first else ': none yet'
        entries = judged(root, spec_list or specs.tracked_specs(root), db)
    except (store.Broken, store.sqlite3.Error) as e:
        out.write('mutate: no record of runs to read: %s\n' % e)
        return 2
    told(entries, since, not spec_list, out)
    return 0
