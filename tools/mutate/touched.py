"""`tools/mutate.py --touched [REV]`: the mutation entries that a change made stale, found by a
compile and not by a run of their oracles.

A change can leave an entry without its line (`--check-spec` says that), and one with its line but
without a mutant that builds: a type or a name that the mutant uses is another now. That is so for
the entries of a changed file, and for those of a file that includes a changed header. This checks
the first and compiles the mutants of both, the likeliest first: the branch's new entries and those
of the changed files, then those whose new text holds a name of a changed line, a rare name before a
common one, then by how many includes lie between. One that a run proved at this same code is left
out.

A header can be included by the files of thousands of entries, so it ends after LIMIT seconds and
says which it did not reach."""
import collections
import difflib
import os
import re
import subprocess

import merge_base
import mutants_build

from . import apply
from . import estimate
from . import held
from . import proven
from . import reasons
from . import since
from . import spec as specs
from . import unproven
from .includes import Includes

LIMIT = 220  # seconds; with the reading before, under the inner tier's 5 minutes
WORD = re.compile(r'[A-Za-z_]\w+')
# Words of a changed line that say nothing about which mutants it breaks.
COMMON = set('auto bool break case char class const consteval constexpr continue default do else '
             'false final for if inline int long namespace noexcept nullptr operator private '
             'public return short signed static std struct switch template this true typename '
             'unsigned using vtr void while'.split())
BESIDE = 'what this reads could be one of its mutants: wait for it to end'


def base_of(root, rev=None):
    """The commit whose difference to the working tree is the change: where the branch left `rev`
    (None: main), but while a merge is not committed the commit that it brings, so that what
    that changed does not count. None when there is no such commit."""
    if rev is None and merge_base.merging(root):
        rev = 'MERGE_HEAD'
        found = since.git_lines(['rev-parse', rev], root)
    else:
        found = since.git_lines(['merge-base', rev or merge_base.with_main(root)[0] or '', 'HEAD'],
                                root)
    return found[0] if found else None


def changed_since(root, base):
    """The paths that differ from the commit `base`, untracked files included."""
    return {f for args in (['diff', '--name-only', base, '--'],
                           ['ls-files', '--others', '--exclude-standard'])
            for f in since.git_lines(args, root) or ()}


def names_of(change):
    """The names on the lines that differ in the changed files of `change` (a reasons.Change)."""
    out = set()
    for f in change.code:
        old, new = ((since.without_comments(f, t) or '').splitlines()
                    for t in (change.old_text[f] or '', change.new_text[f] or ''))
        for line in difflib.unified_diff(old, new, lineterm='', n=0):
            if not line.startswith(('---', '+++', '@@')):
                out |= set(WORD.findall(line[1:]))
    return out - COMMON


def distances(graph, files, changed):
    """{file: how many includes lead from it to the nearest of `changed`} for those of `files`
    from which one does; 0 for a changed one."""
    out = {}
    for f in files:
        seen, todo = {f}, collections.deque([(f, 0)])
        while todo:
            at, far = todo.popleft()
            if at in changed:
                out[f] = far
                break
            for g in graph.included(at):
                if g not in seen:
                    seen.add(g)
                    todo.append((g, far + 1))
    return out


def chosen(root, base):
    """({(spec, index): entry} whose mutant the change since `base` may have broken, the likeliest
    first; how many files of code changed)."""
    change = reasons.Change(root, changed_since(root, base), since.text_at_commit(base, root))
    entries = {}
    for spec in specs.tracked_specs(root):
        try:
            found = specs.json.loads(specs.read_text(os.path.join(root, spec)))
        except (OSError, ValueError):
            continue  # check_specs says so
        entries.update({(spec, i): m for i, m in enumerate(found)
                        if isinstance(m, dict) and {'file', 'from', 'to'} <= set(m)})
    fresh = {(spec, i): m for spec, i, m in unproven.branch_entries(root, base)}
    entries.update(fresh)
    far = distances(Includes(root, since.tracked(root)), {m['file'] for m in entries.values()},
                    change.code)
    reached = [at for at, m in entries.items() if at in fresh or m['file'] in far]
    names = names_of(change)
    used = {at: names & set(WORD.findall(entries[at]['to'])) for at in reached}
    # A name that few mutants use, as a function's, says more than one of many, as uint32_t.
    times = collections.Counter(n for found in used.values() for n in found)

    def order(at):
        file = entries[at]['file']
        if at in fresh or file in change.code:
            return 0, 0
        return min((times[n] for n in used[at]), default=len(reached)) + 1, far[file]
    return {at: entries[at] for at in sorted(reached, key=order)}, len(change.code)


def main(root, rev=None, all_of_them=False, jobs=4):
    """The exit status: 0 when every entry that the change touches has its line and a mutant that
    builds, 1 when one has not, 2 when nothing could be judged, 3 when only the time ran out."""
    why = held.refusal(root, BESIDE)
    if why:
        print(why)
        return 2
    base = base_of(root, rev)
    if base is None:
        print('mutate: --touched: no commit to compare with: %s' % (rev or 'no main here'))
        return 2
    stale = specs.check_specs(specs.touched_specs(sorted(changed_since(root, base)), root, base),
                              root, specs.ctest_tables(root))
    entries, files = chosen(root, base)
    proved = proven.Proofs(apply.Tree(root), specs.DEFAULT_PRESET).proven(list(entries.values()))
    todo = {at: m for at, m in entries.items() if id(m) not in proved
            and apply.mutant_of(m, root)[0] is not None}  # else check_specs has named it
    short = subprocess.run(['git', 'rev-parse', '--short', base], cwd=root, capture_output=True,
                           text=True).stdout.strip()
    print('mutate: --touched: %d file(s) of code changed since %s: %d entries of them or of what '
          'includes them, %d proven at this code, %d to compile' % (
              files, short, len(entries), len(proved), len(todo)), flush=True)
    broken, unknown = mutants_build.build(root, todo, float('inf') if all_of_them else LIMIT, jobs)
    late = [at for at, reason in unknown.items() if reason == mutants_build.LATE]
    mutants_build.tell(broken, {at: w for at, w in unknown.items() if at not in late}, todo)
    if late:
        print('mutate: --touched: stopped after %s, the likeliest first: %d mutants not compiled, '
              'of %d specs; --yes compiles them too' % (
                  estimate.duration(LIMIT), len(late), len({spec for spec, _ in late})))
    print('mutate: --touched: %d built, %d did not, %d not known, %d not reached%s' % (
        len(todo) - len(broken) - len(unknown), len(broken), len(unknown) - len(late), len(late),
        '; and entries without their line, above' if stale else ''))
    return 1 if stale or broken else 3 if late else 0
