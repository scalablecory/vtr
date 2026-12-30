"""The command line of tools/mutate.py (its docstring is the help)."""
import argparse
import contextlib
import json
import os
import re
import shlex
import signal
import subprocess
import sys
import threading
import time

from . import apply
from . import changed as changed_
from . import compile as compile_
from . import estimate
from . import oracle
from . import proven
from . import reasons
from . import rename
from . import selection
from . import since
from . import skipping
from . import spec as specs
from . import staged
from . import times
from . import verdicts
from .warn import merge_base
import once  # noqa: E402  an option given twice (tools/, which holds this package)

# A run that is likely to take more than this many seconds (estimate.Total) needs --yes.
YES_OVER = 600
# The part of it that a refusal offers stays under this: an estimate is not exact.
PART = 0.9 * YES_OVER
# One that is still running after this many seconds stops before its next oracle without it.
STOP_AFTER = YES_OVER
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
    # Repeated --spec (and --check-spec) options add up: the last one alone ran once.
    ap.add_argument('--spec', action='append', metavar='SPEC[,SPEC...]',
                    help='run the entries of these specs (repeatable)')
    ap.add_argument('--check', action='store_true',
                    help='with --spec: validate the spec without building')
    ap.add_argument('--check-spec', nargs='*', action='extend', metavar='SPEC',
                    help='validate specs without building (default: every tracked one)')
    ap.add_argument('--changed', nargs='?', const='main', metavar='REV',
                    help='with --check-spec: the specs this branch changed since REV '
                    '(default main), whose entries\' files it changed, or whose tests or '
                    'cases it may have renamed')
    ap.add_argument('--touched', nargs='?', const='', metavar='REV',
                    help='run no oracle: name the entries that the branch\'s change since REV '
                    '(default: where it left main) left without their line, and those whose '
                    'mutant does not compile now, also of files that include a changed header')
    ap.add_argument('--unproven', action='store_true',
                    help='run nothing: name the entries, of --spec or of every tracked spec, '
                    'that no recorded run proves at the code as it is')
    ap.add_argument('--list', action='store_true',
                    help='print the selected entries per spec, and run nothing')
    ap.add_argument('--estimate', '--dry-run', dest='estimate', action='store_true',
                    help='print per spec the selected entries by oracle kind and what they '
                    'would cost, and run nothing')
    ap.add_argument('--yes', action='store_true',
                    help='run also when the estimate, or the run itself, is over %d minutes'
                         % (YES_OVER // 60))
    # What every run does since E75; older notes name it.
    ap.add_argument('--keep-going', action='store_true', help=argparse.SUPPRESS)
    ap.add_argument('--since', metavar='REV',
                    help='only entries added since REV, or whose code or oracle changed '
                    'since; without --spec, of every tracked spec')
    ap.add_argument('--all-inputs', action='store_true',
                    help='with --since: also entries whose test is built from a changed file '
                    'outside its tests and the mutated file (another component\'s)')
    ap.add_argument('--reason', metavar='REASON[,REASON...]',
                    help='with --since: only entries that one of these reasons selects, '
                    '`entry,function,case` for those whose text, code or killing test case '
                    'changed; --list names the reasons of each. They are: '
                    + ', '.join(reasons.RUN + reasons.LEFT_OUT))
    ap.add_argument('--skip-proven', action='store_true',
                    help='leave out the selected entries that an earlier run here proved at '
                    'the same code (the summary counts them)')
    ap.add_argument('--rerun-failed', nargs='?', const='', metavar='FILE',
                    help='the entries that did not pass in the last run here, or in the run '
                    'whose verdict file is FILE, on its preset and --timeout unless given')
    ap.add_argument('--show-output', action='store_true',
                    help='print the end of the oracle\'s output for each entry that does not '
                    'pass (its verdict file keeps more)')
    ap.add_argument('--ignore-added', action='store_true',
                    help='with --since: a file added since REV changes no old entry\'s '
                    'oracle (a new source of its test); entries added since still run')
    ap.add_argument('--indices', action='store_true',
                    help='print each spec\'s selected entry indices on one line, as --only '
                    'takes them, and run nothing')
    ap.add_argument('--with-patch', metavar='PATCH',
                    help='with --check-spec or --check: a filter may name a TEST_CASE '
                    'that PATCH adds (a review\'s; per entry: "needs_patch": true)')
    ap.set_defaults(all_specs=False, proved=[], here=0)  # here: entries whose oracle skips
    ap.set_defaults(places={})  # {id(entry): (its spec's path, its index)}, for the verdicts
    ap.add_argument('--only', metavar='N[,A-B,new,branch...]',
                    help='with --spec: only these entries; A-B a range, new those not in '
                    'HEAD\'s copy of the spec, branch those not in its copy where the '
                    'branch left main (their merge base); new and branch without --spec: of '
                    'every tracked spec. never-ran, alone: those of the branch that no run here '
                    'saw pass')
    ap.add_argument('--near-hunks', type=int, metavar='N',
                    help='with --since, for the end of a batch: of the entries that the branch '
                    'did not add only those within N lines of a changed line of their file, or '
                    'whose filter names a changed case; with --only never-ran also what that '
                    'selects. The others are listed with the reason')
    ap.add_argument('--match', metavar='REGEX', help='with --spec: only entries it finds')
    ap.add_argument('--test', dest='by_test', metavar='NAME[,NAME...]',
                    help='only the entries whose oracle is one of these tests (a "test", a '
                    '`check.py test` in a "cmd", or a word of the "cmd"); without --spec, '
                    'of every tracked spec')
    ap.add_argument('--compile', action='store_true',
                    help='with --check: compile every mutant, and run no oracle (a run '
                    'compiles them first without it)')
    ap.add_argument('--no-compile', action='store_true',
                    help='skip the compile pass that runs before any oracle')
    ap.add_argument('-j', '--jobs', type=int, default=compile_.JOBS, metavar='N',
                    help='mutants compiled at once before the oracles, which run one after '
                         'another (%(default)s)')
    ap.add_argument('--no-baseline', action='store_true',
                    help='skip running each oracle on the unmodified tree first')
    ap.add_argument('--at', metavar='REV', help='run in a worktree of REV')
    ap.add_argument('--append-to', metavar='SPEC',
                    help='write what the run kills into SPEC: a single mutation (needs --why), '
                    'or the entries of --spec FILE, a list of proposed ones')
    ap.add_argument('--why', help="a single mutation's why, for --append-to")
    ap.add_argument('--rename-prefix', nargs=2, metavar=('OLD', 'NEW'),
                    help='every entry\'s file and cmd path under directory OLD moves under '
                    'NEW (a dry run; --write writes)')
    ap.add_argument('--write', action='store_true', help='with --rename-prefix: write')
    ap.add_argument('--union', nargs='+', metavar='SPEC',
                    help='merge the other specs (and conflict sides) into the first')
    ap.add_argument('--cmd', help='a shell command as the oracle, in place of TEST')
    ap.add_argument('--timeout', type=int, metavar='S',
                    help='seconds a "cmd" oracle may run (default: %d, or for a script\'s '
                    'mutant %d times its baseline time, at least %d)'
                    % (oracle.DEFAULT_TIMEOUT, oracle.SCALE, oracle.FLOOR))
    ap.add_argument('--quiet', '-q', action='store_true',
                    help='print only the lines that are not [killed], the summary, and once '
                    'a minute how far the run is')
    ap.add_argument('--stats', action='store_true',
                    help='with --check-spec or --check: entries per oracle, and the tests '
                    'and filters checked or not')
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--self-test', action='store_true')
    ap.add_argument('-p', '--preset', help='default: %s' % specs.DEFAULT_PRESET)
    # FILE --from A --to B TEST: positionals around the options.
    return ap, once.refuse_two(ap).parse_intermixed_args(argv)


def indices_since(spec, muts, rev, root):
    """The indices of the entries of `spec` (read as `muts`) not in its copy at `rev`; none
    when `rev` is None."""
    if rev is None:
        return set()
    fresh = specs.entries_since(spec, muts, rev, root)
    return {i for i, m in enumerate(muts) if m in fresh}


def branch_base(ap, root, required=True):
    """The merge base of main (or origin/main, whichever is later) and HEAD, where the branch
    left main (`--only branch`). With no such base, an error when `required`, else None."""
    base = merge_base.with_main(root)[0]
    if base:
        return base
    if required:
        ap.error('--only branch: no merge base of main and HEAD')
    return None


def names_no_index(only):
    """Whether --only's text holds words alone, which mean the same in every spec."""
    words = {w.strip() for w in (only or '').split(',')} - {''}
    return bool(words) and words <= {'new', 'branch', selection.NEVER}


def load_selection(ap, a, root, since_state=None, closing=None):
    """(index, entry) pairs to run, from --spec and its selectors or a single mutation.
    `since_state`, with --since, is a selection.Since, one for every spec of the run, and
    `closing` a selection.Closing."""
    if (a.only or a.match) and not a.spec:
        ap.error('--only and --match need --spec')
    if a.by_test and not a.spec:
        ap.error('--test selects entries of specs: give --spec, or no mutation')
    if a.spec:
        if not os.path.isfile(a.spec):
            ap.error('no spec %s' % a.spec)
        muts = json.loads(specs.read_text(a.spec))
        for m in muts:
            if not m.get('test') and not m.get('cmd'):
                ap.error('%s: a mutation of %s has neither "test" nor "cmd"'
                         % (a.spec, m.get('file')))
        keep = only = match = None
        if a.since:
            keep, taken, left = since_state.select(a.spec, muts, a.since, root)
            # With every tracked spec (--since and no --spec), one that selects nothing
            # stays silent; the total counts what it left out.
            if (keep or not a.all_specs) and not closing:  # which tells it at its end
                print('mutate: %s: %d of %d entries selected since %s%s' % (
                    os.path.basename(a.spec), len(keep), len(muts), a.since,
                    selection.counted(taken)))
                if left:
                    print('mutate: %s: %s' % (os.path.basename(a.spec),
                                              selection.left_out(left, a.reason)))
        words = [w.strip() for w in a.only.split(',')] if a.only else []
        new = branch = None
        if selection.NEVER in words:  # which `closing` chooses of the branch's, or of --since's
            only = None if a.since else indices_since(a.spec, muts, closing.base, root)
        elif a.only:
            if 'new' in words:
                new = indices_since(a.spec, muts, 'HEAD', root)
            if 'branch' in words:
                branch = indices_since(a.spec, muts, branch_base(ap, root), root)
            try:
                only = specs.parse_only(a.only, len(muts), new, branch)
            except ValueError as e:
                ap.error('--only %s: %s: %s' % (a.only, os.path.basename(a.spec), e))
        if a.match:
            try:
                match = re.compile(a.match)
            except re.error as e:
                ap.error('--match: %s' % e)
        sel = specs.select(muts, only, match, keep)
        if a.by_test:
            names = {n for n in a.by_test.split(',') if n}
            sel = [(i, m) for i, m in sel if since.runs_test(m, names)]
        if closing:
            sel = closing.keep(a.spec, muts, sel)
        elif (a.only or a.match or a.by_test) and (sel or not a.all_specs):
            hint = ''
            if not sel and new == set():
                # The usual cause: the entries were committed before they ran.
                committed = indices_since(a.spec, muts, branch_base(ap, root, False), root)
                if committed:
                    hint = (' (the branch has committed %d new entr%s: --only branch)'
                            % (len(committed), 'y' if len(committed) == 1 else 'ies'))
            print('mutate: %s: %d of %d entries selected%s' % (os.path.basename(a.spec),
                                                              len(sel), len(muts), hint))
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


def closing_asked(ap, a, tree, state):
    """The selection.Closing that --near-hunks and `--only never-ran` ask for, or None."""
    words = {w.strip() for w in (a.only or '').split(',')} - {''}
    never = selection.NEVER in words
    if never and len(words) > 1:
        ap.error('--only %s: the word goes alone' % a.only)
    if never and a.at:
        ap.error('--only %s: what ran is known of this checkout\'s entries, not of --at\'s'
                 % selection.NEVER)
    if a.near_hunks is None and not never:
        return None
    rev = a.since or branch_base(ap, tree.root)
    return selection.Closing(tree.root, rev, a.near_hunks, never, state,
                             os.environ.get('VTR_MUTATE_SAVE'))


def main(doc, argv=None, root=ROOT):
    """Runs the command line `argv` (sys.argv's by default) against the checkout at
    `root`; `doc` is tools/mutate.py's docstring, the help."""
    # The files a run holds open (the lock) close when it returns, also in a test that
    # calls main in its own process.
    with contextlib.ExitStack() as held:
        return run_main(doc, argv, root, held)


def run_main(doc, argv, root, held):
    """main's body; `held` closes what it enters when main returns."""
    began = time.monotonic()
    ap, a = parse_args(doc, argv)
    # --spec A,B,C (or --spec A --spec B): several specs in one run, each oracle's baseline
    # once, a summary line per spec as it finishes and one for the run.
    spec_list = [s for arg in a.spec or [] for s in arg.split(',') if s]
    a.spec = None  # load_selection's: the spec being read
    if len(spec_list) > 1 and a.only and not names_no_index(a.only):
        ap.error('--only takes one spec (its indices are that spec\'s); use --match, or '
                 '--only new or branch')
    if a.changed is not None and a.check_spec is None:
        ap.error('--changed goes with --check-spec')
    if a.near_hunks is not None and (not a.since or a.near_hunks < 0):
        ap.error('--near-hunks takes a number of lines, 0 or more, and goes with --since')
    if a.ignore_added and not a.since:
        ap.error('--ignore-added goes with --since')
    if a.all_inputs and not a.since:
        ap.error('--all-inputs goes with --since')
    if a.reason is not None and (not a.since or a.all_inputs):
        ap.error('--reason goes with --since, and without --all-inputs, whose reason is elsewhere')
    if a.with_patch and a.check_spec is None and not a.check:
        ap.error('--with-patch goes with --check-spec or --check')
    if (a.list or a.estimate or a.indices) and (a.check or a.check_spec is not None
                                                or a.append_to or a.restore or a.union):
        ap.error('--list, --indices and --estimate show what a run would do: not with '
                 '--check, --check-spec, --append-to, --restore or --union')
    if a.touched is not None:
        if (spec_list or a.file or a.since or a.only or a.match or a.by_test or a.append_to or a.at
                or a.check or a.check_spec is not None or a.restore or a.union or a.preset
                or a.rerun_failed is not None or a.list or a.estimate or a.indices):
            ap.error('--touched picks the entries itself, in this checkout, each on its own '
                     'preset, and runs no oracle: only REV, --yes and -j go with it')
        from . import touched  # it imports tools/mutants_build.py, which imports this package
        return touched.main(root, a.touched or None, a.yes, max(1, a.jobs))
    if a.unproven:
        if (a.file or a.since or a.only or a.match or a.by_test or a.append_to or a.at or a.check
                or a.check_spec is not None or a.restore or a.union or a.preset or a.skip_proven
                or a.rerun_failed is not None or a.list or a.estimate or a.indices):
            ap.error('--unproven lists entries and runs none: only --spec goes with it')
        missing = [s for s in spec_list if not os.path.isfile(s)]
        if missing:
            ap.error('no spec %s' % missing[0])
        from . import standing
        return standing.main(root, [os.path.relpath(os.path.abspath(s), root) for s in spec_list])
    # VTR_MUTATE_SAVE moves the originals' directory (the unit tests: a run of theirs must
    # not restore the files of a real run in progress).
    tree = apply.Tree(root, os.environ.get('VTR_MUTATE_SAVE'))
    failed, given = None, a.preset
    known = specs.preset_names(root) if given else None
    if known is not None and given not in known:
        ap.error('-p %s: CMakePresets.json has no such preset' % given)
    if a.rerun_failed is not None:
        if (spec_list or a.file or a.since or a.only or a.match or a.by_test or a.append_to
                or a.at or a.check or a.check_spec is not None or a.restore or a.union):
            ap.error('--rerun-failed selects the entries itself, in this checkout: not with a '
                     'mutation, --spec, another selection, --append-to, --at, --check, '
                     '--check-spec, --restore or --union')
        failed = failed_groups(ap, a, tree)
    a.preset = a.preset or specs.DEFAULT_PRESET
    if a.self_test:
        return oracle.self_test()
    if a.write and not a.rename_prefix:
        ap.error('--write goes with --rename-prefix')
    if a.rename_prefix:
        # Specs only: no mutant, so no lock. --spec names the specs, else every tracked one.
        return rename.main(a.rename_prefix[0], a.rename_prefix[1], a.write, root,
                           [os.path.relpath(os.path.abspath(s), root) for s in spec_list]
                           or None)
    if a.union:
        held = specs.conflicted(a.union[1:])
        if held:
            ap.error('--union resolves the conflict of the first spec and adds the entries of the '
                     'others to it, and %s holds a conflict too: one call for each, --union %s'
                     % (' and '.join(held), ', --union '.join(a.union)))
        n, gone = specs.union(a.union[0], a.union[1:])
        print('mutate: union: %d entr%s added to %s' % (n, 'y' if n == 1 else 'ies',
                                                         a.union[0]))
        if gone is None:
            print('mutate: union: git does not hold where the two sides parted, so an entry that '
                  'one of them deleted is there again')
        for m in gone or ():
            print('mutate: union: one side deleted, or changed, so it is left out: %s: %s -> %s' % (
                m.get('file'), json.dumps(m.get('from'))[:60], json.dumps(m.get('to'))[:40]))
        return 0
    if a.stats and a.check_spec is None and not a.check:
        ap.error('--stats goes with --check-spec or --check')
    if a.check_spec is not None and a.changed is not None:
        if a.check_spec:
            ap.error('--check-spec --changed takes no SPEC: it picks them')
        if not is_commit(a.changed, root):
            ap.error('--changed: %s is not a commit' % a.changed)
        base = since.git_lines(['merge-base', a.changed, 'HEAD'], root) or [a.changed]
        chosen = specs.touched_specs(sorted(since.changed_files(a.changed, root)), root,
                                     base[0])
        print('mutate: check-spec: %d spec(s) changed since %s, or with an entry whose file '
              'or test did' % (len(chosen), a.changed))
        if not chosen:
            return 0
        return specs.check_specs(chosen, root, specs.ctest_tables(root), a.stats,
                                 with_patch=patch_arg(a, root))
    if a.check_spec is not None:
        return specs.check_specs(a.check_spec or specs.tracked_specs(root), root,
                                 specs.ctest_tables(root), a.stats,
                                 with_patch=patch_arg(a, root))
    if a.check and not spec_list:
        ap.error('--check needs --spec')
    if a.compile and a.no_compile:
        ap.error('--compile and --no-compile contradict each other')
    checked = 0
    if a.check:
        checked = specs.check_specs([os.path.relpath(os.path.abspath(s), root)
                                     for s in spec_list], root, specs.ctest_tables(root),
                                    a.stats, with_patch=patch_arg(a, root))
        if not a.compile:
            return checked
    if a.append_to:
        refused = append_refused(a, spec_list)
        if refused:
            ap.error('--append-to: ' + refused)
    showing = a.list or a.estimate or a.indices
    if a.at:
        if a.append_to:
            ap.error('--append-to records what this checkout kills, not --at')
        at = checkout_at(a.at, root)
        if at is None:
            ap.error('--at: %s is not a commit' % a.at)
        if showing:
            # Shown, not run: the specs as REV has them, selected in REV's tree (a
            # selection before and after a change, in one call each).
            spec_list = [os.path.join(at, os.path.relpath(os.path.abspath(s), root))
                         for s in spec_list]
        else:
            spec_list = [os.path.abspath(s) for s in spec_list]
        if a.file and os.path.isabs(a.file):
            a.file = os.path.relpath(a.file, root)
        tree = apply.Tree(at)
    # Everything below writes files of the tree (a mutant, a restore): one run at a time,
    # and a leftover original is restored only by the run that holds the lock, so never
    # while the run that saved it is alive. `lock` stays open until main returns. --list
    # and --estimate write nothing, and run beside a live run.
    lock, holder = (True, None) if showing else apply.take_lock(tree)
    if lock is None:
        print('mutate: refused: another mutate.py run (PID %s) holds %s; wait for it to end, '
              'or run in another worktree' % (holder, os.path.relpath(apply.lock_path(tree),
                                                                      tree.root)))
        return 1
    if lock is not True:
        held.enter_context(lock)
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
            home = tree.root if a.at and showing else root  # shown at REV: REV's specs
            spec_list = [os.path.join(home, s) for s in specs.tracked_specs(home)]
            a.all_specs = True
        tables.ahead_of(specs.entries_or_none(s) for s in spec_list)
        since_state = selection.Since(
            reasons.Change(tree.root, since.changed_files(a.since, tree.root),
                           since.text_at(a.since, tree.root), tables,
                           lambda: since.tracked(tree.root), a.ignore_added),
            selection.reasons_asked(ap, a))
    if (a.by_test or names_no_index(a.only)) and not spec_list:
        if a.file:
            ap.error('%s selects entries of specs: give --spec, or no mutation'
                     % ('--test' if a.by_test else '--only'))
        # --test alone: every tracked spec's entries with that oracle; --only new or branch:
        # those that this tree or the branch added to any.
        home = tree.root if a.at and showing else root
        spec_list = [os.path.join(home, s) for s in specs.tracked_specs(home)]
        a.all_specs = True
    closing = closing_asked(ap, a, tree, since_state)
    if failed is None:
        groups = selection_groups(ap, a, spec_list, tree.root, since_state, closing)
    else:
        spec_list, groups = failed
        if not groups:
            return 0
    chosen = [m for _, sel in groups for _, m in sel]
    if given and chosen and all(m.get('cmd') for m in chosen) and not a.indices:
        print('mutate: -p %s changes nothing here: each selected entry has a command of its own '
              '("cmd"), which names its preset' % given)
    left = sum(since_state.left.values()) if since_state else 0
    if left and len(spec_list) > 1 and not a.indices:
        print('mutate: in all: %s' % selection.left_out(since_state.left, a.reason))
    a.never = 0
    if closing:
        left += closing.dropped()
        for line in closing.report(not a.quiet) if not a.indices else ():
            print(line)
        a.never = closing.never
        if not chosen:
            print('mutate: nothing to run: no entry is selected')
            return 1
    if a.by_test and not any(sel for _, sel in groups):
        print('mutate: no selected entry\'s oracle is %s' % a.by_test)
        return 1
    if a.match and not a.since and not any(sel for _, sel in groups):
        print('mutate: no entry%s matches %s' % (' of --only' if a.only else '', a.match))
        return 1
    if a.append_to and spec_list:
        bare = [apply.label_of(m, tree.root, i) for _, sel in groups for i, m in sel
                if not m.get('why')]
        if bare:
            ap.error('--append-to: every entry needs a "why": %s' % '; '.join(bare))
    proofs = proven.Proofs(tree, a.preset, a.timeout)
    skipped = 0
    if a.skip_proven and not a.check:
        done = proofs.proven([m for _, sel in groups for _, m in sel])
        skipped = len(done)
        a.proved = [m for _, sel in groups for _, m in sel if id(m) in done]
        if done and not a.indices:
            for name, sel in groups:
                n = sum(id(m) in done for _, m in sel)
                if n:
                    print('mutate: %s: %d of %d selected entries are proven at this code'
                          % (name or 'the mutation', n, len(sel)))
        groups = [(name, [(i, m) for i, m in sel if id(m) not in done])
                  for name, sel in groups]
    if a.indices:
        for name, sel in groups:
            print('%s: %s' % (name, specs.ranges(index_of(i) for i, _ in sel)))
        return 0
    noted = bool(spec_list and (a.list or not showing) and any(sel for _, sel in groups))
    if noted:
        print(specs.NUMBERING)
    if showing:
        if a.list:
            for _, sel in groups:
                for i, m in sel:
                    print('%s  [%s]%s' % (
                        apply.label_of(m, tree.root, i), m.get('cmd') or '%s%s' % (
                            m['test'], ' "%s"' % m['filter'] if m.get('filter') else ''),
                        '  because: ' + since_state.told(m) if since_state else ''))
        for line in estimate.summary(groups, a.preset, tables, tree, not a.no_baseline,
                                     a.since)[0]:
            print(line)
        return 0
    if not a.check and any(sel for _, sel in groups):
        # What it costs, before anything is built.
        lines, cost = estimate.summary(groups, a.preset, tables, tree, not a.no_baseline,
                                       a.since)
        print(lines[-1])
        if since_state:
            why = [since_state.why[id(m)] for _, sel in groups for _, m in sel]
            other = sum(r not in reasons.OWN for r in why)
            if 2 * other > len(why):
                print('mutate: %d of these %d entries run because of a changed oracle or build, '
                      'not a change to the entry or the code it mutates' % (other, len(why)))
        if cost.likely > YES_OVER and not a.yes:
            print('mutate: refused: %s: over %d min needs --yes%s' % (
                cost.text(), YES_OVER // 60, '' if cost.basis['measured'] == cost.entries else
                '; what is not measured can be several times too high'))
            some = part_words(a, *estimate.part(
                [g for g in groups if g[1]], a.preset, tables, tree, PART,
                not a.no_baseline, a.since))
            if some:
                print('mutate: a part that fits: ' + shlex.join(['tools/mutate.py'] + some))
                print('mutate: then what is left, again in parts: ' + with_more(
                    argv, '--skip-proven'))
            print('mutate: all at once: ' + with_more(argv, '--yes'))
            return 2
        sys.stdout.flush()
    # A run of some entries checks the whole spec first, without building: an entry it left
    # out may have gone stale (`ci.sh deps` once failed on an entry next to the ones a
    # `--match` run had just passed). The selected entries still run; the exit status says.
    whole = 0
    if spec_list and (a.only or a.match or a.since or a.by_test or failed) and not a.check:
        whole = specs.check_specs([os.path.relpath(os.path.abspath(s), tree.root)
                                   for s in spec_list], tree.root, tables,
                                   numbering=not noted)
        if whole:
            print('mutate: the whole spec has problems (above); the selected entries run, '
                  'and the exit status is 1')
    if apply.restore_all(tree):
        print('(originals left by an interrupted run were restored first)')
    # A signal ends the run through the finally clauses, which end the oracle's processes and
    # restore the file.
    for s in apply.STOPS:
        held.callback(signal.signal, s, signal.signal(s, stop))
    results = []
    log = times.Recorder(tree, a.preset, lambda m: estimate.kind(m, a.preset, tables))
    held.callback(log.save)
    book = verdicts.NoBook()
    if not a.check and any(sel for _, sel in groups):
        book = verdicts.Book(tree, sys.argv[1:] if argv is None else argv, a.preset, a.timeout,
                             a.places, [m for _, sel in groups for _, m in sel],
                             failed is not None)
        held.callback(book.close)
        book.history = history_of(tree, a, proofs)
        print('mutate: each verdict goes to %s' % os.path.relpath(book.path, tree.root))
        sys.stdout.flush()

    def in_time():
        """Called before each oracle: a run without --yes starts none past the limit."""
        if not a.yes and time.monotonic() - began > STOP_AFTER:
            raise OutOfTime
    before = file_ids(tree), staged.Index(tree.root)
    if a.quiet:
        held.callback(tell(lambda: progress(results, sum(len(sel) for _, sel in groups),
                                            time.monotonic() - began)))
    try:
        status = run_groups(a, groups, tree, bool(whole), bool(checked), results, log, left,
                            skipped, proofs, in_time, book)
        status = status if settled(a, tree, before, groups) else 1
        book.end(status)
        if len(results) == sum(len(sel) for _, sel in groups):
            log.whole([m for _, sel in groups for _, m in sel], a.since,
                      time.monotonic() - began)
        return status
    except Stopped as e:
        proofs.save()
        append_proved(a, tree.root)
        settled(a, tree, before, groups)
        book.end(130)
        print('mutate: stopped by %s: %d of %d entries have a verdict (%d killed); the others '
              'did not run' % (e, len(results), sum(len(sel) for _, sel in groups),
                               results.count('killed')))
        if proofs.kept():  # else it would begin again
            print('mutate: continue with: ' + with_more(argv, '--skip-proven'))
        return 130
    except OutOfTime:
        proofs.save()
        append_proved(a, tree.root)
        settled(a, tree, before, groups)
        book.end(OUT_OF_TIME)
        oracle.summarize(results, None, left, skipped, a.here, a.never)
        print(out_of_time(argv, time.monotonic() - began, len(results),
                          sum(len(sel) for _, sel in groups) - a.here, proofs.kept()))
        return OUT_OF_TIME


def history_of(tree, a, proofs):
    """What gives each verdict to the record of runs (tools/ci/history/record.py), with the
    entry's key and the digest of its code from `proofs`; None when it cannot be loaded."""
    try:
        sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
        from ci.history import record
    except Exception:  # noqa: BLE001  recording never fails a run
        return None
    return record.Mutations(tree.root, a.preset, proofs.key,
                            lambda m: (proofs.ran.get(proofs.key(m)) or (None, None))[1])


def file_ids(tree):
    """{path: id of its content} of the repository's files that an oracle may read; {} when
    git cannot say. What the run itself writes is none of them, also where git does not
    ignore it."""
    own = os.path.relpath(tree.save, tree.root) + os.sep
    try:
        return {p: i for p, i in proven.Files(tree.root).ids.items()
                if not p.endswith(('.md', 'mutations.json')) and not p.startswith(own)}
    except proven.Unreadable:
        return {}


def settled(a, tree, before, groups):
    """After the last oracle: whether every file is as it was (apply.check_restored) and git
    was given no mutant (staged.py), and a line that names the other files that changed and
    that an oracle of the run reads (changed.py). `before`: file_ids and a staged.Index from
    before the first mutant."""
    before, index = before
    whole = apply.check_restored(tree)
    whole = index.report(tree.mutants) and whole
    after = file_ids(tree)
    skip = set(tree.mutated) | {os.path.relpath(os.path.abspath(a.append_to), tree.root)
                                if a.append_to else None}
    changed = sorted(p for p in set(before) | set(after)
                     if before.get(p) != after.get(p) and p not in skip)
    read = sorted(changed_.read_by([m for _, sel in groups for _, m in sel], changed, tree.root,
                                   a.preset)) if changed else []
    if read:
        print('[WARNING] %d other file(s) changed during the run, so a verdict may be of '
              'other code: %s%s' % (len(read), ', '.join(read[:5]),
                                    ', ...' if len(read) > 5 else ''))
    if len(read) < len(changed):
        print('mutate: %d other file(s) changed during the run that no oracle of it is known to '
              'read' % (len(changed) - len(read)))
    return whole


# The exit status of a run that stopped at its limit, as tools/wait.py's for "not done yet".
OUT_OF_TIME = 3
# That of a run whose every verdict passed, but which left out entries whose oracle skips on
# this machine: not a full pass, and nothing to fix here.
SKIPPED_HERE = 4


def out_of_time(argv, seconds, judged, entries, proved):
    """The last lines of a run that stopped at STOP_AFTER."""
    lines = 'mutate: stopped after %s, over the limit without --yes: %d of %d entries have a ' \
            'verdict, %d left' % (estimate.duration(seconds), judged, entries, entries - judged)
    if not proved:  # it would come no further
        return lines + '; none is proven, so --yes is needed to get further'
    if proved < judged:
        lines += '; %d verdict(s) are no proof and run again' % (judged - proved)
    return lines + '\nmutate: continue with: ' + with_more(argv, '--skip-proven')


def with_more(argv, option):
    """The command line `argv` (sys.argv's by default) with `option`, to paste."""
    argv = list(sys.argv[1:] if argv is None else argv)
    return shlex.join(['tools/mutate.py'] + argv + [option] * (option not in argv))


def part_words(a, whole, entries):
    """The options that run a part of the selection, as estimate.part gives it: the specs
    that fit `whole` with the selectors of `a`, else the `entries` of the first one by their
    indices. None when no entry fits, and for what names no spec of this checkout."""
    if whole and a.rerun_failed is not None:  # which selects for itself: one spec, by index
        whole, entries = [], whole[0][1]
    if a.at or not a.places or not (whole or entries):
        return None

    def spec(sel):
        return a.places[id(sel[0][1])][0]
    if whole:
        words = ['--spec', ','.join(spec(sel) for _, sel in whole)]
        for name, value in (('--since', a.since), ('--reason', a.reason), ('--only', a.only),
                            ('--near-hunks', None if a.near_hunks is None else str(a.near_hunks)),
                            ('--match', a.match), ('--test', a.by_test)):
            words += [name, value] * bool(value)
        words += [name for name, given in (
            ('--ignore-added', a.ignore_added), ('--all-inputs', a.all_inputs),
            ('--skip-proven', a.skip_proven)) if given]
    else:
        words = ['--spec', spec(entries),
                 '--only', specs.ranges(index_of(i) for i, _ in entries)]
    for name, value in (('-p', a.preset if a.preset != specs.DEFAULT_PRESET else None),
                        ('-j', a.jobs if a.jobs != compile_.JOBS else None),
                        ('--timeout', a.timeout), ('--append-to', a.append_to)):
        words += [name, str(value)] * bool(value)
    return words + [name for name, given in (
        ('--no-compile', a.no_compile), ('--no-baseline', a.no_baseline),
        ('--show-output', a.show_output), ('--quiet', a.quiet)) if given]


class OutOfTime(Exception):
    """The run is over its limit and was not given --yes."""


class Stopped(BaseException):
    """A signal asked the run to end; str() is the signal's name."""


def stop(signum, _):
    # A second one would cut the clean-up short.
    for s in apply.STOPS:
        signal.signal(s, signal.SIG_IGN)
    raise Stopped(signal.Signals(signum).name)


TELL_EVERY = 60  # seconds


def progress(results, count, seconds):
    """The line of a quiet run, None once each entry has its verdict: the summary comes last."""
    if len(results) == count:
        return None
    bad = sum(r not in ('killed', 'expected') for r in results)
    return 'mutate: %d of %d entries done after %d min%s' % (
        len(results), count, round(seconds / 60), ', %d not killed' % bad if bad else '')


def tell(line, every=None):
    """Prints what `line` returns, if anything, each TELL_EVERY seconds, on a thread, for a
    compile or an oracle may take minutes; the function to call at the end."""
    ended = threading.Event()

    def run():
        while not ended.wait(every or TELL_EVERY):
            text = line()
            if text:
                print(text, flush=True)
    thread = threading.Thread(target=run, daemon=True)
    thread.start()

    def end():
        ended.set()
        thread.join()
    return end


def run_groups(a, groups, tree, whole, checked, results, log, left, skipped, proofs, in_time,
               book):
    """Runs the selected entries of `groups`; the exit status. Each entry's verdict is
    appended to `results` and written to `book` (a verdicts.Book) as it is known, `log` (a
    times.Recorder) gets the times, `proofs` (a proven.Proofs) the verdicts, and the summary
    says that --since left out `left` entries and --skip-proven `skipped`. `in_time` is
    called before each oracle and may raise."""
    many = len(groups) > 1
    # Every spec's mutants are compiled first (seconds each), so one that does not build
    # shows before any oracle's build and run (--check returned above unless --compile), and
    # keeps no other from its verdict. --check --compile does only this, and all of it.
    seen, took = {}, {}
    may_skip = [] if a.check or a.no_baseline or a.no_compile else skipping.first(
        [m for _, sel in groups for _, m in sel], tree.root)
    if may_skip:
        print('mutate: first the baselines of the tests with a case that may skip here:')
        oracle.baseline(may_skip, a.preset, a.timeout, tree.root, seen, took, log, in_time)
        sys.stdout.flush()
    until = float('inf') if a.check else time.monotonic() + compile_.LIMIT
    ready, dbs = [], {}
    for name, sel in groups:
        sel, early = apply.applicable(sel, tree.root, book)
        if not a.no_compile:
            sel, broken = compile_.compile_pass(sel, a.preset, tree, dbs, log, book,
                                                max(1, a.jobs), until=until)
            early += broken
        ready.append((name, sel, early))
    invalid = sum(early for _, _, early in ready)
    if a.check:
        return 1 if invalid or checked else 0
    if invalid:
        print('mutate: %d of %d selected mutant(s) cannot be written or do not build (above): '
              'the others run, and the exit status is 1'
              % (invalid, sum(len(sel) for _, sel in groups)))
        sys.stdout.flush()
    # One spec at a time, its summary printed when it finishes, so a run cut short (a
    # timeout) keeps the verdicts of the specs it finished.
    refused, left_out = [], 0
    for name, sel, early in ready:
        if sel and not a.no_baseline and oracle.baseline([m for _, m in sel], a.preset,
                                                         a.timeout, tree.root, seen, took,
                                                         log, in_time):
            sound = [(i, m) for i, m in sel if seen[oracle.oracle_key(
                m, a.preset, a.timeout)] in ('survived', oracle.SKIPS)]
            if not sound:
                print('mutate: refused%s: an oracle fails without any mutation, so every mutant '
                      'would count as killed (fix it, or --no-baseline if it is known)'
                      % (' ' + name if many else ''))
                refused.append(name)
                continue
            broken = [e for e in sel if e not in sound]
            print('mutate: %s: %d of %d entries NOT RUN (%s): their oracle fails without any '
                  'mutation, so each would count as killed (fix it, or --no-baseline if it is '
                  'known); the others run, and the exit status is 1' % (
                      name, len(broken), len(sel), specs.ranges(index_of(i) for i, _ in broken)))
            left_out += len(broken)
            sel = sound
        here = [(i, m) for i, m in sel if seen.get(
            oracle.oracle_key(m, a.preset, a.timeout)) == oracle.SKIPS]
        if here:
            print('mutate: %s: not run, the oracle skips on this machine (above)' % (
                '%s: %d entries (%s)' % (name, len(here), specs.ranges(
                    index_of(i) for i, _ in here)) if name else 'the mutation'))
            a.here += len(here)
            for _, m in here:
                book.skips(m)
            sel = [e for e in sel if e not in here]
        first = len(results)
        results += ['invalid'] * early
        if not a.no_baseline:
            proofs.baseline([m for _, m in sel])
        for i, m in sel:
            in_time()
            proofs.start(m)
            results.append(oracle.mutate(m, a.preset, tree, a.timeout, i, a.quiet, took, log,
                                         book, a.show_output))
            proofs.verdict(m, results[-1])
            if results[-1] in ('killed', 'expected'):
                a.proved.append(m)
            sys.stdout.flush()
        if many:
            oracle.summarize(results[first:], name)
            sys.stdout.flush()
    if refused and not results:
        return 1
    append_proved(a, tree.root, len(results) + skipped)
    if any(oracle.builds(m) for _, sel, _ in ready for _, m in sel):
        print('mutate: the programs in build/ are still those of the last mutant: build again '
              'before you run one by hand (check.py test does)')
    if refused:
        print('mutate: the specs %s did not run (their baseline fails)' % ', '.join(refused))
    if left_out:
        print('mutate: %d entries did not run (their oracle fails without a mutation, above)'
              % left_out)
    proofs.save()  # before the last line, which stays the summary
    if proofs.told():
        print(proofs.told())
    return oracle.summarize(results, None, left, skipped, a.here, a.never) or (
        1 if whole or refused or left_out else SKIPPED_HERE if a.here else 0)


def append_refused(a, spec_list):
    """Why --append-to cannot go with the other options, or None."""
    if not spec_list:
        return None if a.why else 'a single mutation needs --why'
    if a.why:
        return 'with --spec each entry has its own "why", not --why'
    if os.path.realpath(a.append_to) in [os.path.realpath(s) for s in spec_list]:
        return '%s is the list of proposed entries itself' % a.append_to
    return None


def append_proved(a, root, judged=None):
    """With --append-to, writes the entries this run (or, with --skip-proven, an earlier
    one) proved into its SPEC, and says so. `judged`: the entries with a verdict, of a run
    that ended by itself. After the last oracle, not as each is killed: one may read SPEC."""
    if not a.append_to:
        return
    proved = [dict(m, why=a.why or m['why']) for m in a.proved]
    added = specs.record(a.append_to, proved, root, a.preset)
    line = 'mutate: %s: %d appended' % (a.append_to, added)
    if len(proved) > added:
        line += ', %d already there' % (len(proved) - added)
    if judged is not None and judged > len(proved):
        line += ', %d not appended (not killed)' % (judged - len(proved))
    print(line)


def selection_groups(ap, a, spec_list, root, since_state, closing=None):
    """[(spec name, its selected (label, entry) pairs)], one per spec in order, or one
    (None, ...) for a single mutation. With several specs an entry's label names its spec
    (`#N` alone would be ambiguous); with --since over every tracked spec, those that
    select nothing are left out."""
    if not spec_list:
        return [(None, load_selection(ap, a, root, since_state))]
    groups = []
    for s in spec_list:
        a.spec = s
        sel = load_selection(ap, a, root, since_state, closing)
        a.places.update({id(m): (os.path.relpath(os.path.abspath(s), root), i)
                         for i, m in sel})
        if len(spec_list) > 1:
            sel = [('%s#%d' % (os.path.basename(s), i), m) for i, m in sel]
        if sel or not a.all_specs:
            groups.append((os.path.basename(s), sel))
    return groups


def failed_groups(ap, a, tree):
    """(the specs, selection_groups' value) of --rerun-failed: the entries that did not pass
    in a run here, as their specs have them now. Takes that run's preset and --timeout where
    none is given, and names each entry that is gone. No groups when nothing is left."""
    files = [a.rerun_failed] if a.rerun_failed else verdicts.files(tree)[-1:]
    if not files:
        ap.error('--rerun-failed: no run here has written its verdicts')
    try:
        head, places, judged = verdicts.failed(files[0])
    except (OSError, ValueError, KeyError) as e:
        ap.error('--rerun-failed: %s' % e)
    a.preset = a.preset or head['preset']
    a.timeout = a.timeout or head['timeout']
    name = os.path.relpath(files[0], tree.root)
    print('mutate: %s: %d of its %d entries have a verdict; %d to rerun, on %s' % (
        name, judged, head['entries'], len(places), a.preset))
    if [p for p in places if p['spec'] is None]:  # a single mutation
        return [], [(None, [(None, places[0]['entry'])])]
    specs_of, groups = list(dict.fromkeys(p['spec'] for p in places)), []
    for s in specs_of:
        path = os.path.join(tree.root, s)
        muts = json.loads(specs.read_text(path)) if os.path.isfile(path) else []
        found = {}
        for p in places:
            if p['spec'] == s:
                i = verdicts.locate(p, muts)
                if i is None:
                    print('[GONE] %s: no such entry now, so it does not run' % apply.label_of(
                        p['entry'], tree.root, '%s#%s' % (s, p['index'])))
                else:
                    found[i] = muts[i]
        a.places.update({id(m): (s, i) for i, m in found.items()})
        if found:
            groups.append((s, sorted(found.items())))
    if len(groups) > 1:
        groups = [(s, [('%s#%d' % (os.path.basename(s), i), m) for i, m in sel])
                  for s, sel in groups]
    return ([os.path.join(tree.root, s) for s, _ in groups],
            [(os.path.basename(s), sel) for s, sel in groups])


def index_of(label):
    """An entry's index from its label: N, or 'SPEC#N' in a run of several specs."""
    return label if isinstance(label, int) else int(label.rsplit('#', 1)[1])


def patch_arg(a, root):
    """--with-patch's path relative to `root` (as an entry's needs_patch is), or None."""
    if not a.with_patch:
        return None
    return os.path.relpath(os.path.abspath(a.with_patch), root)


def is_commit(rev, root):
    return subprocess.run(['git', 'rev-parse', '--verify', '-q', rev + '^{commit}'], cwd=root,
                          capture_output=True).returncode == 0
