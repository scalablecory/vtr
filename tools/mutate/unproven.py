"""The mutation entries that a branch added and that no run has judged: `check.py gate` fails with
them, and names them at its end with `--only`, since an entry that never ran proves nothing and
looks like one that did.

A verdict is one of the last runs' (verdicts.py) or a kept record (proven.py), in this checkout or
in another worktree of the repository. One of older code counts: `older` says how many are, and
`mutate.py --skip-proven` leaves out those proven at this one. An entry whose last verdict is no
pass is named with it. One whose oracle skipped when it was run here can have no verdict on this
machine: a note says so."""
import json
import os

from . import proven
from . import since
from . import spec as specs
from . import times
from . import verdicts
from .apply import Tree

GOOD = ('killed', 'expected')
SKIPS = 'its oracle skips on this machine'


def branch_entries(root, base):
    """[(spec, index, entry)] of the entries that are not in their spec at the commit `base`."""
    out = []
    changed = since.changed_files(base, root)
    for spec in sorted(f for f in changed if f.endswith('mutations.json')
                       and not f.startswith('plan/')):
        path = os.path.join(root, spec)
        if not os.path.isfile(path):
            continue
        entries = json.loads(specs.read_text(path))
        fresh = specs.entries_since(path, entries, base, root)
        out += [(spec, i, m) for i, m in enumerate(entries) if m in fresh]
    return out


def last_verdicts(entries, tree):
    """{index in `entries`: the last verdict that a run of `tree` (apply.Tree) gave it}."""
    found = {}
    wanted = {json.dumps(m, sort_keys=True): i for i, m in enumerate(entries)}
    # The records first, which keep no survivor's successor: a later run's file has the last word.
    proofs = proven.Proofs(tree, 'linux-gcc')
    for i, m in enumerate(entries):
        record = proofs.records.get(proofs.key(m))
        if record:
            found[i] = record['verdict']
    for path in verdicts.files(tree):
        try:
            judged, skipped = verdicts.read(path)[1], verdicts.read(path, 'skips')[1]
        except (OSError, ValueError):
            continue
        for one in judged + skipped:
            i = wanted.get(json.dumps(one['entry'], sort_keys=True))
            if i is not None and ('verdict' in one or i not in found):
                found[i] = one.get('verdict', SKIPS)
    return found


def unproven(root, base, save=None):
    """([(spec, index, its last verdict or None)] of the branch's entries without a pass, how many
    the branch has)."""
    entries = branch_entries(root, base)
    last = on_this_machine([m for *_, m in entries], root, save)
    return [(spec, index, last.get(i)) for i, (spec, index, _) in enumerate(entries)
            if last.get(i) not in GOOD], len(entries)


def on_this_machine(entries, root, save=None):
    """{index in `entries`: its last verdict, of this checkout or else of another worktree}."""
    trees = [Tree(root, save)] + ([] if save or not entries else [
        Tree(d) for d in times.worktrees(root)])
    left, last = list(range(len(entries))), {}
    for tree in trees:
        if not left:
            break
        found = last_verdicts([entries[i] for i in left], tree)
        for at, i in enumerate(left):
            if at in found:
                last.setdefault(i, found[at])
        left = [i for i in left if i not in last]
    return last


def older(root, base, save=None):
    """What a gate says of the entries of the branch that passed, but not at the code as it is, so
    far as this checkout's records tell; nothing when there are none."""
    entries = branch_entries(root, base)
    without = {(spec, index) for spec, index, _ in unproven(root, base, save)[0]}
    proofs = proven.Proofs(Tree(root, save), 'linux-gcc')
    now = proofs.proven([m for *_, m in entries])
    old = [(spec, index, m) for spec, index, m in entries
           if (spec, index) not in without and id(m) not in now]
    if not old:
        return []
    run, commands = {}, sum(bool(m.get('cmd')) for *_, m in old)
    for spec, index, _ in old:
        run.setdefault(spec, []).append(index)
    return ['[note] %d of the branch\'s %d mutation entries passed, but at older code%s:' % (
        len(old), len(entries), ' (%s by a command, for which any changed file of the tree is '
        'newer code)' % ('all' if commands == len(old) else commands) if commands else '')] + [
        '    tools/mutate.py --spec %s --only %s' % (spec, specs.ranges(indices))
        for spec, indices in run.items()]


def lines(root, base, save=None, mark='[note]'):
    """What a gate says of them, `mark` first: nothing when every entry of the branch has passed
    once."""
    all_, count = unproven(root, base, save)
    without = [one for one in all_ if one[2] != SKIPS]
    skipping = [] if len(without) == len(all_) else [
        '[note] %d of the branch\'s %d mutation entries ran nowhere: %s' % (
            len(all_) - len(without), count, SKIPS)]
    if not without:
        return skipping
    by, run = {}, {}
    for spec, index, verdict in without:
        by.setdefault((spec, verdict), []).append(index)
        run.setdefault(spec, []).append(index)
    return skipping + [
        '%s %d of the branch\'s %d mutation entries have no verdict that proves them:' % (
            mark, len(without), count)] + [
        '    %s: %s: %s' % (spec, specs.ranges(indices), verdict or 'never ran')
        for (spec, verdict), indices in by.items()] + [
        # Not `--only branch --skip-proven`, which also takes what a later change can affect: a
        # run started for two entries took 62.
        '    ' + '; '.join('tools/mutate.py --spec %s --only %s' % (spec, specs.ranges(indices))
                          for spec, indices in run.items())]
