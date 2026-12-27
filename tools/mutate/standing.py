"""`mutate.py --unproven [--spec F]`: the mutation entries without a verdict that proves them at the
code as it is, over all tracked specs or the named ones. Runs and builds nothing.

What ran is read from the record of runs that this checkout shares with its worktrees
(tools/ci/history/store.py), and whether that was at this code from its fingerprints, which need no
build. An entry's key is its own text: one whose "file", "from" or test was edited, as by a move,
has no run until it runs again. In this order:

  no pass      the last verdict was a survivor, a mutant that did not build or a hang
  no run       none is recorded on this machine, or its oracle always skipped
  other code   it passed, at another state of the code, or it cannot be told at which (the
               build folder of its preset is not configured here)"""
import collections
import datetime
import json
import os
import sys
import time

from . import spec as specs

NO_PASS, NO_RUN, OTHER, PROVEN = 'no pass', 'no run', 'passed at other code', 'proven'
SHOWN = 20  # specs named without --spec, those with the most entries first


def state(facts):
    """Which of the four a score.Facts is."""
    if facts.failed_last:
        return NO_PASS
    if not facts.passes:
        return NO_RUN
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
        out += [(it.spec, it.index, state(it.facts), it.facts.last and it.facts.last['outcome'])
                for it in items]
    return sorted(out, key=lambda e: e[:2])


def told(entries, since, whole, out):
    """Prints `entries` (judged's): each spec's indices, or with `whole` (every spec was asked
    for) those of no pass alone and counts of the SHOWN specs with the most others."""
    by, of = collections.defaultdict(list), collections.defaultdict(collections.Counter)
    for spec, index, what, verdict in entries:
        of[spec][what] += 1
        if what == NO_PASS or (what != PROVEN and not whole):
            by[(NO_PASS, NO_RUN, OTHER).index(what), spec,
               'last verdict ' + verdict if what == NO_PASS else what].append(index)
    for (_, spec, what), indices in sorted(by.items()):
        out.write('%s: %s: %s\n' % (spec, specs.ranges(indices), what))
    left = {spec: n[NO_RUN] + n[OTHER] for spec, n in of.items() if n[NO_RUN] + n[OTHER]}
    most = sorted(left, key=lambda s: (-left[s], s)) if whole else []
    for s in most[:SHOWN]:
        out.write('%s: of %d entries %d without a run, %d passed at other code\n' % (
            s, sum(of[s].values()), of[s][NO_RUN], of[s][OTHER]))
    if most[SHOWN:]:
        out.write('(%d more specs; --spec F --unproven names the entries of one)\n' % len(
            most[SHOWN:]))
    count = sum(of.values(), collections.Counter())
    out.write('mutate: %d whose last verdict was no pass; by %s, %d of %d entries have no verdict '
              'at this code: %d without a run, %d that passed at other code\n' % (
                  count[NO_PASS], since, len(entries) - count[PROVEN], len(entries),
                  count[NO_RUN], count[OTHER]))


def reach(first, now):
    """How far back the record goes whose first run was at `first` (None: it has none)."""
    if first is None:
        return "this machine's record, which has no run yet"
    hours = max(0, int(now - first)) // 3600
    return "this machine's record of the last %s (since %s)" % (
        '%d hours' % hours if hours < 72 else '%d days' % (hours // 24),
        datetime.datetime.fromtimestamp(first).strftime('%Y-%m-%d %H:%M'))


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
        since = reach(first, time.time())
        entries = judged(root, spec_list or specs.tracked_specs(root), db)
    except (store.Broken, store.sqlite3.Error) as e:
        out.write('mutate: no record of runs to read: %s\n' % e)
        return 2
    told(entries, since, not spec_list, out)
    return 0
