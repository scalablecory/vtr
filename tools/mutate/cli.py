"""The command line of tools/mutate.py (its docstring is the help)."""
import argparse
import json
import os
import re
import signal
import subprocess
import sys

from . import apply
from . import compile as compile_
from . import oracle
from . import since
from . import spec as specs

# tools/mutate/cli.py: the checkout is two levels up.
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))


def checkout_at(rev, root):
    """The root of a worktree of the repository at `root` at `rev` (a commit), made once and
    kept in build/mutate-at/<commit> so its build tree is reused."""
    sha = subprocess.run(['git', 'rev-parse', '--verify', '-q', rev + '^{commit}'], cwd=root,
                         capture_output=True, text=True).stdout.strip()
    if not sha:
        return None
    path = os.path.join(root, 'build', 'mutate-at', sha[:12])
    if not os.path.isdir(path):
        subprocess.run(['git', 'worktree', 'add', '--detach', '-q', path, sha], cwd=root,
                       check=True, capture_output=True)
        print('mutate: made a worktree of %s at %s' % (rev, os.path.relpath(path, root)))
    return path


def parse_args(doc, argv=None):
    ap = argparse.ArgumentParser(description=doc.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=doc.split('\n\n', 1)[1])
    ap.add_argument('file', nargs='?')
    ap.add_argument('test', nargs='?')
    ap.add_argument('filter', nargs='?')
    ap.add_argument('--from', dest='old')
    ap.add_argument('--to', dest='new')
    ap.add_argument('--spec')
    ap.add_argument('--check', action='store_true',
                    help='with --spec: validate the spec without building')
    ap.add_argument('--check-spec', nargs='*', metavar='SPEC',
                    help='validate specs without building (default: every tracked one)')
    ap.add_argument('--since', metavar='REV',
                    help='only entries added since REV, or whose file or oracle changed '
                    'since; without --spec, of every tracked spec')
    ap.set_defaults(all_specs=False)
    ap.add_argument('--only', metavar='N[,N...]', help='with --spec: only these entries')
    ap.add_argument('--match', metavar='REGEX', help='with --spec: only entries it finds')
    ap.add_argument('--compile', action='store_true',
                    help='with --check: compile every mutant, and run no oracle (a run '
                    'compiles them first without it)')
    ap.add_argument('--no-compile', action='store_true',
                    help='skip the compile pass that runs before any oracle')
    ap.add_argument('--no-baseline', action='store_true',
                    help='skip running each oracle on the unmodified tree first')
    ap.add_argument('--at', metavar='REV', help='run in a worktree of REV')
    ap.add_argument('--append-to', metavar='SPEC',
                    help='write a single killed mutation into SPEC (needs --why)')
    ap.add_argument('--why', help="the entry's why, for --append-to")
    ap.add_argument('--union', nargs='+', metavar='SPEC',
                    help='merge the other specs (and conflict sides) into the first')
    ap.add_argument('--cmd', help='a shell command as the oracle, in place of TEST')
    ap.add_argument('--timeout', type=int, default=300, help='seconds, for --cmd')
    ap.add_argument('--quiet', '-q', action='store_true',
                    help='print only the lines that are not [killed], and the summary')
    ap.add_argument('--stats', action='store_true',
                    help='with --check-spec or --check: entries per oracle, and the tests '
                    'and filters checked or not')
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--self-test', action='store_true')
    ap.add_argument('-p', '--preset', default='linux-gcc')
    # FILE --from A --to B TEST: positionals around the options.
    return ap, ap.parse_intermixed_args(argv)


def load_selection(ap, a, root, since_state=None):
    """(index, entry) pairs to run, from --spec and its selectors or a single mutation.
    `since_state` is (the ctest tables, the files changed since --since's REV), read once
    for every spec of the run."""
    if (a.only or a.match) and not a.spec:
        ap.error('--only and --match need --spec')
    if a.spec:
        muts = json.loads(specs.read_text(a.spec))
        for m in muts:
            if not m.get('test') and not m.get('cmd'):
                ap.error('%s: a mutation of %s has neither "test" nor "cmd"'
                         % (a.spec, m.get('file')))
        keep = only = match = None
        if a.since:
            tables, changed = since_state
            added, old = since.select_since(a.spec, muts, a.since, root, tables, changed)
            keep = added + old
            # With every tracked spec (--since and no --spec), one that selects nothing
            # stays silent.
            if keep or not a.all_specs:
                print('mutate: %s: %d entr%s since %s (%d added, %d whose file or oracle '
                      'changed)' % (os.path.basename(a.spec), len(keep),
                                    'y' if len(keep) == 1 else 'ies', a.since, len(added),
                                    len(old)))
        if a.only:
            try:
                only = {int(x) for x in a.only.split(',') if x}
            except ValueError:
                ap.error('--only takes entry indices: %s' % a.only)
            if any(not 0 <= i < len(muts) for i in only):
                ap.error('--only: %s has entries 0 to %d' % (a.spec, len(muts) - 1))
        if a.match:
            try:
                match = re.compile(a.match)
            except re.error as e:
                ap.error('--match: %s' % e)
        sel = specs.select(muts, only, match, keep)
        if a.only or a.match:
            print('mutate: %d of %d entries selected' % (len(sel), len(muts)))
        return sel
    if a.file and a.cmd and a.old is not None and a.new is not None and not a.test:
        return [(None, {'file': a.file, 'from': a.old, 'to': a.new, 'cmd': a.cmd})]
    if a.file and a.test and not a.cmd and a.old is not None and a.new is not None:
        m = {'file': a.file, 'from': a.old, 'to': a.new, 'test': a.test}
        if a.filter:
            m['filter'] = a.filter
        return [(None, m)]
    ap.error('give FILE --from OLD --to NEW TEST [FILTER], FILE --from OLD --to NEW '
             "--cmd 'COMMAND', or --spec")


def main(doc, argv=None, root=ROOT):
    """Runs the command line `argv` (sys.argv's by default) against the checkout at
    `root`; `doc` is tools/mutate.py's docstring, the help."""
    ap, a = parse_args(doc, argv)
    # --spec A,B,C: several specs in one run, with one baseline and one summary.
    spec_list = [s for s in a.spec.split(',') if s] if a.spec else []
    if len(spec_list) > 1 and a.only:
        ap.error('--only takes one spec (its indices are that spec\'s); use --match')
    # VTR_MUTATE_SAVE moves the originals' directory (the unit tests: a run of theirs must
    # not restore the files of a real run in progress).
    tree = apply.Tree(root, os.environ.get('VTR_MUTATE_SAVE'))
    if a.self_test:
        return oracle.self_test()
    if a.union:
        n = specs.union(a.union[0], a.union[1:])
        print('mutate: union: %d entr%s added to %s' % (n, 'y' if n == 1 else 'ies',
                                                         a.union[0]))
        return 0
    if a.stats and a.check_spec is None and not a.check:
        ap.error('--stats goes with --check-spec or --check')
    if a.check_spec is not None:
        return specs.check_specs(a.check_spec or specs.tracked_specs(root), root,
                                 specs.ctest_tables(root), a.stats)
    if a.check and not a.spec:
        ap.error('--check needs --spec')
    if a.compile and a.no_compile:
        ap.error('--compile and --no-compile contradict each other')
    checked = 0
    if a.check:
        checked = specs.check_specs([os.path.relpath(os.path.abspath(s), root)
                                     for s in spec_list], root, specs.ctest_tables(root),
                                    a.stats)
        if not a.compile:
            return checked
    if a.append_to and (a.spec or not a.why):
        ap.error('--append-to takes a single mutation (not --spec) and --why')
    if a.at:
        if a.append_to:
            ap.error('--append-to records what this checkout kills, not --at')
        at = checkout_at(a.at, root)
        if at is None:
            ap.error('--at: %s is not a commit' % a.at)
        spec_list = [os.path.abspath(s) for s in spec_list]
        if a.file and os.path.isabs(a.file):
            a.file = os.path.relpath(a.file, root)
        tree = apply.Tree(at)
    # Everything below writes files of the tree (a mutant, a restore): one run at a time,
    # and a leftover original is restored only by the run that holds the lock, so never
    # while the run that saved it is alive. `lock` stays open until main returns.
    lock, holder = apply.take_lock(tree)
    if lock is None:
        print('mutate: refused: another mutate.py run (PID %s) holds %s; wait for it to end, '
              'or run in another worktree' % (holder, os.path.relpath(apply.lock_path(tree),
                                                                      tree.root)))
        return 1
    if a.restore:
        print('%d file(s) restored' % apply.restore_all(tree))
        return 0
    since_state = None
    tables = specs.ctest_tables(tree.root)
    if a.since:
        if subprocess.run(['git', 'rev-parse', '--verify', '-q', a.since + '^{commit}'],
                          cwd=tree.root, capture_output=True).returncode != 0:
            ap.error('--since: %s is not a commit' % a.since)
        if not spec_list:
            if a.file:
                ap.error('--since selects entries of specs: give --spec, or no mutation')
            # --since alone: every tracked spec (after a merge, every entry it may affect).
            spec_list = [os.path.join(root, s) for s in specs.tracked_specs(root)]
            a.all_specs = True
        since_state = (tables, since.changed_files(a.since, tree.root))
    if len(spec_list) > 1:
        # Each entry's label names its spec: `#N` alone would be ambiguous.
        sel = []
        for s in spec_list:
            a.spec = s
            sel += [('%s#%d' % (os.path.basename(s), i), m)
                    for i, m in load_selection(ap, a, tree.root, since_state)]
    else:
        a.spec = spec_list[0] if spec_list else None
        sel = load_selection(ap, a, tree.root, since_state)
    # A run of some entries checks the whole spec first, without building: an entry it left
    # out may have gone stale (`ci.sh deps` once failed on an entry next to the ones a
    # `--match` run had just passed). The selected entries still run; the exit status says.
    whole = 0
    if spec_list and (a.only or a.match or a.since) and not a.check:
        whole = specs.check_specs([os.path.relpath(os.path.abspath(s), tree.root)
                                   for s in spec_list], tree.root, tables)
        if whole:
            print('mutate: the whole spec has problems (above); the selected entries run, '
                  'and the exit status is 1')
    if apply.restore_all(tree):
        print('(originals left by an interrupted run were restored first)')
    # A signal ends the run through the finally clauses, which restore the file.
    for s in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, lambda *_: sys.exit(130))
    sel, early = apply.applicable(sel, tree.root)
    # Every run compiles its mutants first (seconds each), so one that does not build shows
    # before any oracle's build and run (--check returned above unless --compile).
    if not a.no_compile:
        sel, broken = compile_.compile_pass(sel, a.preset, tree)
        early += broken
        if a.check:
            return 1 if early or checked else 0
    if sel and not a.no_baseline and oracle.baseline([m for _, m in sel], a.preset,
                                                     a.timeout, tree.root):
        print('mutate: refused: an oracle fails without any mutation, so every mutant '
              'would count as killed (fix it, or --no-baseline if it is known)')
        return 1
    results = ['invalid'] * early
    for i, m in sel:
        results.append(oracle.mutate(m, a.preset, tree, a.timeout, i, a.quiet))
        sys.stdout.flush()
    if a.append_to and results == ['killed']:
        m = sel[0][1]
        m = dict(m, file=os.path.relpath(os.path.abspath(os.path.join(tree.root, m['file'])),
                                         tree.root), why=a.why)
        if specs.append_entry(a.append_to, m):
            print('mutate: appended to %s' % a.append_to)
        else:
            print('mutate: %s already holds this entry' % a.append_to)
    elif a.append_to:
        print('mutate: not appended to %s: the mutation was not killed' % a.append_to)
    return oracle.summarize(results) or whole
