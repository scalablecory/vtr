"""The mutation entries that a branch added and that no run has judged: what `check.py gate` names
at its end, since an entry that never ran proves nothing and looks like one that did.

A verdict is one of the last runs' (verdicts.py) or a kept record (proven.py), in this checkout or
in another worktree of the repository. One of older code counts: `mutate.py --skip-proven` says
which are proven at this one. An entry whose last verdict is no pass is named with it."""
import json
import os

from . import proven
from . import since
from . import spec as specs
from . import times
from . import verdicts
from .apply import Tree

GOOD = ('killed', 'expected')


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
            judged = verdicts.read(path)[1]
        except (OSError, ValueError):
            continue
        for one in judged:
            i = wanted.get(json.dumps(one['entry'], sort_keys=True))
            if i is not None:
                found[i] = one['verdict']
    return found


def unproven(root, base, save=None):
    """([(spec, index, its last verdict or None)] of the branch's entries without a pass, how many
    the branch has)."""
    entries = branch_entries(root, base)
    trees = [Tree(root, save)] + ([] if save or not entries else [
        Tree(d) for d in times.worktrees(root)])
    left, last = list(range(len(entries))), {}
    for tree in trees:
        if not left:
            break
        found = last_verdicts([entries[i][2] for i in left], tree)
        for at, i in enumerate(left):
            if at in found:
                last.setdefault(i, found[at])
        left = [i for i in left if i not in last]
    return [(spec, index, last.get(i)) for i, (spec, index, _) in enumerate(entries)
            if last.get(i) not in GOOD], len(entries)


def lines(root, base, save=None):
    """What a gate says of them: nothing when every entry of the branch has passed once."""
    without, count = unproven(root, base, save)
    if not without:
        return []
    by, run = {}, {}
    for spec, index, verdict in without:
        by.setdefault((spec, verdict), []).append(index)
        run.setdefault(spec, []).append(index)
    return ['[note] %d of the branch\'s %d mutation entries have no verdict that proves them:' % (
        len(without), count)] + [
        '    %s: %s: %s' % (spec, specs.ranges(indices), verdict or 'never ran')
        for (spec, verdict), indices in by.items()] + [
        # Not `--only branch --skip-proven`, which also takes what a later change can affect: a
        # run started for two entries took 62.
        '    tools/mutate.py --spec %s --only %s' % (spec, specs.ranges(indices))
        for spec, indices in run.items()]
