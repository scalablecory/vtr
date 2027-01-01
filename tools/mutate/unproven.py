"""The mutation entries that a branch added and that no run has judged: `check.py gate` fails with
them, and names them at its end with `--only`, since an entry that never ran proves nothing and
looks like one that did.

A verdict is one of the last runs' (verdicts.py) or a kept record (proven.py), in this checkout or
in another worktree of the repository. One of older code counts: `older` says how many are, and
`mutate.py --skip-proven` leaves out those proven at this one. An entry whose last verdict is no
pass is named with it. One whose oracle skipped when it was run here can have no verdict on this
machine: a note says so. One that main has too, with the same text but for the file, moved with its
code and needs no run of its own (`moved`); one that the branch itself added and moved does."""
import json
import os

from . import proven
from . import since
from . import spec as specs
from . import times
from . import verdicts
from .apply import Tree
from .warn import merge_base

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


def moved(root, base, entries):
    """Of `entries` (branch_entries') the indices of those that are an entry of their spec at `base`
    but for the file, which the spec no longer has: code went to another file, and they with it."""
    gone, out = {}, set()
    for i, (spec, _, m) in enumerate(entries):
        if spec not in gone:
            now = json.loads(specs.read_text(os.path.join(root, spec)))
            gone[spec] = [without_file(old) for old in specs.entries_at(spec, base, root)
                          if old not in now]
        if without_file(m) in gone[spec]:
            gone[spec].remove(without_file(m))  # one entry of two files is two
            out.add(i)
    return out


def without_file(entry):
    return {k: v for k, v in entry.items() if k != 'file'}


class Named:
    """`entries` by the names that the records have for them: `keys` and `texts`, a name for each.
    They are the same in every worktree, and thousands of entries are looked for in fifty."""

    def __init__(self, entries, root):
        proofs = proven.Proofs(Tree(root), 'linux-gcc')
        self.keys = [proofs.key(m) for m in entries]
        self.texts = [json.dumps(m, sort_keys=True) for m in entries]


def last_verdicts(named, left, tree):
    """{index: the last verdict that a run of `tree` (apply.Tree) gave it}, of the entries `named`
    (Named) with an index in `left`."""
    found = {}
    wanted = {named.texts[i]: i for i in left}
    # The records first, which keep no survivor's successor: a later run's file has the last word.
    records = proven.Proofs(tree, 'linux-gcc').records
    for i in left if records else ():
        record = records.get(named.keys[i])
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
    went = moved(root, base, entries)
    return [(spec, index, last.get(i)) for i, (spec, index, _) in enumerate(entries)
            if last.get(i) not in GOOD and (i in last or i not in went)], len(entries)


def to_run(root):
    """What `--check-spec` says of them, a line for each spec, since commit_checks.py shows only
    lines with [note]: a new entry, or one whose text is newer than its last run."""
    base, run = merge_base.with_main(root)[0], {}
    try:
        found = unproven(root, base)[0] if base else ()
    except (OSError, ValueError):  # a spec that is no JSON, which the check itself tells
        return []
    for spec, index, verdict in found:
        if verdict != SKIPS:
            run.setdefault(spec, []).append(index)
    return ['[note] no run has passed an entry with this text; run it: tools/mutate.py --spec %s '
            '--only %s' % (spec, specs.ranges(indices)) for spec, indices in run.items()]


def on_this_machine(entries, root, save=None):
    """{index in `entries`: its last verdict, of this checkout or else of another worktree}."""
    trees = [Tree(root, save)] + ([] if save or not entries else [
        Tree(d) for d in times.worktrees(root)])
    left, last, named = list(range(len(entries))), {}, Named(entries, root)
    for tree in trees:
        if not left:
            break
        last.update(last_verdicts(named, left, tree))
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
