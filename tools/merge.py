#!/usr/bin/env python3
"""Merges a worker's branch, in five steps, each a command of its own:

    tools/merge.py start BRANCH      merge without a commit; generated files are regenerated
    tools/merge.py check             the tree's checks, at the same time (about 30 s)
    tools/merge.py commit "x: what it brings" [--trailer LINE]
    tools/merge.py tests [--run]     the tests of what differs from origin/main
    tools/merge.py push [COMMIT] [--dry-run]     to origin's main, never with force

    tools/merge.py -C DIR ...        in another checkout of this repository

`start` names what the branch's worktree holds that its commits do not: an uncommitted or untracked
file stops it (--stray-ok goes on), one that git ignores is only named. A conflict inside a
generated block (GENERATED below) is settled by regenerating it, and one in a ratchet file whose
sides only took entries out by the entries that both kept (tools/merge_ratchet.py); any other stops
the merge with its files named: resolve them, `git add` them, and give the same command again. It
ends before the commit, for the edits that belong in it (plan/claims.md, the notes). BRANCH may be
any commit, `origin/main` too; one that HEAD holds already is said and ends it, exit 0.

`check` runs tools/commit_checks.py's checks on what differs from origin/main, and those a merge
can break whatever changed: the board pages, the source checks, conflict markers, whitespace
errors (not in fuzz corpora) and paths of your home directory in added lines. Run it before or
after the commit: a pass counts for the files, not for the commit.

`commit` ends the merge with the message given, after "Merge " unless it starts with that, and
the Co-Authored-By line of --trailer or of the variable MERGE_TRAILER. It refuses while a file
is in conflict, holds a conflict marker or has changes that were not added, and without such a
line.

`tests` turns each changed component into the word that `check.py test --like` takes, so that
the tests of its users that carry its name run too, and prints the commands, a line for each
word on each preset that has such a test. A component whose own tests do not all hold its name,
or whose name is in more than MANY tests of others, is given by --component-set. `--words A,B`
takes these in place of the components. An application (examples/, platforms/) is tested on one
preset, linux-asan, without its long tests: `ci.sh outer` has it on linux-gcc, and a note gives the
commands of the rest; `-p` runs all of its tests on the presets named. Tests that a gate passed on
these files, in any worktree of this repository, are left out ([gated]): tools/gate_record.py
compares the content of all that they were built from, tools/ and every CMake file included, the
build options and the machine. So it finds them mostly for a branch merged onto the very main that
its worker had merged. --again leaves nothing out, nor does a run of a word that failed on this
code before.

With --run it runs them: word after word on a preset, each with -j tests at a time, the presets
side by side, all under `nice`. It first says how long each preset will take, by the times that its
build tree recorded, and which run is over 5 minutes (tools/merge_cost.py). A line for each preset
and word as it ends, with every failure in full below it; at the end the skips that
tools/known_skips.json knows here, which are no failures. A preset that another `tests --run` in
this checkout is building refuses.

`push` sends HEAD, or COMMIT, an ancestor of it: what was checked goes while newer merges stand
on top of it, committed or not. It refuses when origin/main (fetched first) is no ancestor, a
new commit has no Co-Authored-By line, `check` has not passed on the files of the commit, or a
test that `tests --run` started on its code failed or did not finish; and without COMMIT, when
the tree is not clean. When no test ran at all it only says so. The tests' results are kept by
the content of the code, so a commit of documents or mutation specs alone on top of a tested one
needs `check` and no test again.

An interrupted step leaves nothing to repair: give it again, or `git merge --abort`. The results
are in build/merge/. Exit: 0 done, 1 something failed or needs a hand, 2 refused, nothing done."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import re
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
import check  # noqa: E402
import cmake_tests  # noqa: E402
import commit_checks  # noqa: E402
import gate_reach  # noqa: E402
import merge_ratchet  # noqa: E402
from merge_state import (GOOD, MAIN, REFUSED, base_of, code_of, commit_of,  # noqa: E402
                         content, git, load, names, out, save, say, status, to_the_end)
import merge_tests  # noqa: E402
from mutate import proven  # noqa: E402
from plan import resolve  # noqa: E402  conflict hunks

# The generated files: their paths, and the tool that writes them. A page of the boards is
# generated from its first line to its end, the others between two markers.
GENERATED = (
    (r'design/decisions/README\.md|plan/reviews/README\.md|'
     r'research/protocols/compliance/README\.md', ('tools/indexes.py', 'write')),
    (r'libraries/USAGE\.md', ('tools/usage/usage.py', 'index')),
    (r'platforms/support/[\w.-]+\.md', ('tools/boards.py', 'write')),
    (r'PLAN\.md', ('tools/plan.py', 'write')),
)
BEGIN = re.compile(r'^<!-- generated by tools/')
END = '<!-- end generated -->'

# What `git status` shows in any worktree that was built in.
BUILT = re.compile(r'(^|/)(build|__pycache__)/|\.profraw$')

COAUTHOR = 'Co-Authored-By'
# The variable with that line. No VTR_ name: those count as an input of every gate's record.
TRAILER = 'MERGE_TRAILER'


# -- start

def worktree_of(root, branch):
    """The directory of the worktree that has `branch` checked out, or None."""
    for block in out(root, 'worktree', 'list', '--porcelain').split('\n\n'):
        lines = block.splitlines()
        if 'branch refs/heads/' + branch in lines:
            return lines[0].removeprefix('worktree ')
    return None


def strays(directory):
    """(not committed, ignored by git) files of the worktree, without what a build makes."""
    left = [(how, f) for how, f in status(directory, '--ignored') if not BUILT.search(f)]
    return [f for how, f in left if how != '!!'], [f for how, f in left if how == '!!']


def writer_of(path):
    return next((cmd for rx, cmd in GENERATED if re.fullmatch(rx, path)), None)


def unmerged(root):
    """{path: the stages git holds of it} of the files in conflict."""
    found = {}
    for entry in names(out(root, 'ls-files', '-u', '-z')):
        meta, path = entry.split('\t', 1)
        found.setdefault(path, set()).add(int(meta.split()[2]))
    return found


def ours(text):
    """`text` with this side of each conflict, or None when one lies outside a generated
    block."""
    lines = text.split('\n')
    try:
        spans = resolve.hunks(lines)
    except ValueError:
        return None
    begin = next((i for i, line in enumerate(lines) if BEGIN.match(line)), None)
    if begin is None:
        return None
    end = next((i for i in range(begin, len(lines)) if lines[i] == END), len(lines))
    if any(a < begin or b > end for a, b in spans):
        return None
    return '\n'.join(resolve.first_side(lines, spans))


def settle(root):
    """Takes this side of the generated files in conflict, and what both sides kept of a
    ratchet. The files that need a hand; when there are any, nothing is written."""
    taken, others = {}, []
    for path, stages in sorted(unmerged(root).items()):
        text = None
        ratchet = path in merge_ratchet.PATHS and stages == {1, 2, 3}
        if ratchet or writer_of(path) and stages >= {2, 3}:
            with open(os.path.join(root, path), encoding='utf-8') as f:
                text = f.read()
            text = merge_ratchet.settled(text, *(out(root, 'show', ':%d:%s' % (n, path))
                                                 for n in (1, 2, 3))) if ratchet else ours(text)
        if text is None:
            others.append(path)
        else:
            taken[path] = text
    if others:
        return others
    for path, text in taken.items():
        temporary = os.path.join(root, path) + '.merge-tmp'
        with open(temporary, 'w', encoding='utf-8') as f:
            f.write(text)
        os.replace(temporary, os.path.join(root, path))
    ratchets = [p for p in taken if p in merge_ratchet.PATHS]
    if ratchets:
        out(root, 'add', '--', *ratchets)
        print('settled by what both sides kept: ' + ', '.join(ratchets))
    if len(taken) > len(ratchets):
        print('settled by regenerating: ' + ', '.join(p for p in taken if p not in ratchets))
    return []


def regenerate(root):
    """Runs every writer, for two clean merges can leave a page stale too, and stages what
    they wrote. False when one failed."""
    writers = [cmd for _, cmd in GENERATED if os.path.exists(os.path.join(root, cmd[0]))]
    with ThreadPoolExecutor(len(writers) or 1) as pool:
        results = list(pool.map(lambda cmd: commit_checks.run(cmd, root), writers))
    ok = True
    for cmd, (failed, text, _) in zip(writers, results):
        if failed:
            ok = False
            print('[FAIL] ' + ' '.join(cmd))
            say(text.splitlines()[-20:])
    if not ok:
        return False
    # The pages alone: another file that differs from the index is not this step's.
    pages = [f for how, f in status(root, '--untracked-files=all')
             if how[1] != ' ' and writer_of(f)]
    if pages:
        out(root, 'add', '--', *pages)
    return True


def start(root, args):
    commit = commit_of(root, args.branch)
    if not commit:
        print('[REFUSED] no commit %s' % args.branch)
        return REFUSED
    under_way = commit_of(root, 'MERGE_HEAD')
    if under_way and under_way != commit:
        print('[REFUSED] another merge is under way, of %s: commit it, or git merge --abort'
              % under_way[:12])
        return REFUSED
    if not under_way:
        if not git(root, 'merge-base', '--is-ancestor', commit, 'HEAD').returncode:
            print('nothing to merge: HEAD holds %s (%s) already' % (args.branch, commit[:9]))
            return 0
        directory = worktree_of(root, args.branch)
        if directory and os.path.realpath(directory) != os.path.realpath(root):
            loose, ignored = strays(directory)
            if ignored:
                print('[note] %s holds files that git ignores, so no commit has them:'
                      % args.branch)
                say(ignored)
            if loose:
                print('[%s] %s has files that are not committed:' % (
                    'note' if args.stray_ok else 'REFUSED', args.branch))
                say(loose)
                if not args.stray_ok:
                    return REFUSED
        dirty = [f for _, f in status(root, '--untracked-files=no')]
        if dirty:
            print('[REFUSED] this checkout has changes of its own (after a merge that was '
                  'killed: git reset --merge):')
            say(dirty)
            return REFUSED
        failed, text = to_the_end(root, '-c', 'merge.conflictStyle=merge', 'merge', '--no-ff',
                                  '--no-commit', commit)
        if not commit_of(root, 'MERGE_HEAD'):
            print(text.rstrip())
            return 1 if failed else 0  # refused by git
    others = settle(root)
    if others:
        print('[CONFLICT] resolve these, `git add` them, and give the same command again:')
        say(others, 1000)
        return 1
    if not regenerate(root):
        print('the merge stands without a commit; fix this and give the same command again')
        return 1
    files = out(root, 'diff', '--cached', '--name-only', 'HEAD').splitlines()
    print('merged %s without a commit: %d files. Next: edit what belongs in the merge '
          '(plan/claims.md), `git add` it, tools/merge.py check, tools/merge.py commit "what it '
          'brings"' % (args.branch, len(files)))
    return 0


# -- commit

def commit_step(root, args):
    text, trailer = args.message.strip(), args.trailer or os.environ.get(TRAILER) or ''
    reasons = []
    if not commit_of(root, 'MERGE_HEAD'):
        reasons.append('no merge is under way: tools/merge.py start BRANCH')
    if not text:
        reasons.append('the message is empty')
    said = re.compile('(?im)^%s: *\\S' % COAUTHOR)
    if trailer and not said.match(trailer) or not trailer and not said.search(text):
        reasons.append('no line "%s: ..." for the commit: give --trailer LINE, or set %s'
                       % (COAUTHOR, TRAILER))
    reasons += ['still in conflict: ' + f for f in unmerged(root)]
    left = status(root)
    # A file in conflict is said above.
    reasons += ['changed and not added: ' + f for how, f in left
                if how[1] != ' ' and how != '??' and 'U' not in how]
    reasons += [line for line in git(root, 'diff', '--cached', '--check',
                                     'HEAD').stdout.splitlines() if 'conflict marker' in line]
    if reasons:
        print('[REFUSED] not committed:')
        say(reasons, 1000)
        return REFUSED
    loose = [f for how, f in left if how == '??']
    if loose:
        print('[note] not in the commit, for git does not track them:')
        say(loose)
    if not re.match(r'(?i)merge\b', text):
        text = 'Merge ' + text
    failed, said = to_the_end(root, 'commit', '-q', '-m', text,
                              *(['--trailer', trailer] if trailer else []))
    if failed:
        print('[FAIL] git commit:\n' + said.rstrip())
        return 1
    print('committed ' + out(root, 'log', '-1', '--format=%h %s').strip())
    return 0


# -- check

def look(root):
    """The checks of the lines themselves, as a command that `check` runs beside the others:
    what `git diff --check` finds, and paths of this home directory in added lines."""
    base = base_of(root)
    bad = []
    # Conflict markers count in every file, white space not in a corpus.
    for line in git(root, 'diff', '--check', base).stdout.splitlines():
        if 'conflict marker' in line:
            bad.append(line)
    bad += [line for line in git(root, 'diff', '--check', base, '--', '.',
                                 ':(exclude,glob)**/fuzz/**').stdout.splitlines()
            if not line.startswith('+') and 'conflict marker' not in line]
    home = os.path.expanduser('~').rstrip('/') + '/'
    path = None
    for line in git(root, 'diff', '--unified=0', '--no-color', base).stdout.splitlines():
        if line.startswith('+++ '):
            path = line[4:].removeprefix('b/')
        elif line.startswith('+') and home in line and len(home) > 2:
            bad.append('%s: a path of your home directory: %s' % (path, line[1:].strip()[:80]))
    bad += ['%s: still in conflict' % f for f in unmerged(root)]
    print('\n'.join(bad))
    return 1 if bad else 0


ALWAYS = ('plan', 'docs', 'indexes', 'decisions', 'usage')


def checks_of(root):
    """commit_checks' list, with those that a merge breaks when neither side did always run,
    and what it leaves to `ci.sh deps`."""
    mine = [(name, cmd, (lambda f: True) if name in ALWAYS else reads)
            for name, cmd, reads in commit_checks.CHECKS]
    mine += [('boards', ['tools/boards.py', 'check'], lambda f: True),
             ('source-lint', ['tools/lint/source_lint.py', '--all'], lambda f: True),
             ('lines', [os.path.join(TOOLS, 'merge.py'), '-C', root, 'look'], lambda f: True)]
    return [c for c in mine if os.path.exists(os.path.join(root, c[1][0]))]


def check_step(root, args):
    before = content(root)
    save(root, 'checked', before, False)  # until it has ended
    failed = commit_checks.main(['--since', MAIN], root, checks_of(root))
    if content(root) != before:
        print('[FAIL] files changed while the checks ran: run them again')
        return 1
    save(root, 'checked', before, not failed)
    print('check: %s' % ('FAILED' if failed else 'passed, for these files'))
    return failed


# -- push

def ready(root):
    """[why this checkout is not what its HEAD holds]."""
    if commit_of(root, 'MERGE_HEAD'):
        return ['a merge is under way: commit it first']
    dirty = [f for _, f in status(root)]
    return ['the tree is not clean: ' + gate_reach.list_some(dirty, 5)] if dirty else []


def why_not(root, commit):
    """[why `commit` may not be pushed], after a fetch."""
    if git(root, 'merge-base', '--is-ancestor', MAIN, commit).returncode:
        return ['%s has commits that this one lacks: tools/merge.py start %s, then check'
                % (MAIN, MAIN)]
    reasons = []
    log = out(root, 'log', '--format=%h %s%x01%(trailers:key=' + COAUTHOR + ',valueonly)%x00',
              MAIN + '..' + commit)
    for entry in names(log.strip('\n')):
        title, _, trailer = entry.strip('\n').partition('\x01')
        if not trailer.strip():
            reasons.append('no %s line: %s' % (COAUTHOR, title))
    state = load(root)
    checked = state.get('checked', {}).get(content(root, commit=commit))
    if checked is None:
        reasons.append('tools/merge.py check has not run on these files')
    elif not checked:
        reasons.append('tools/merge.py check did not pass on these files')
    results = state.get('tested', {}).get(content(root, True, commit))
    if results:
        reasons += ['tests: %s: %s' % (k, r) for k, r in sorted(results.items()) if r not in GOOD]
    elif code_of(names(out(root, 'diff', '--name-only', '--no-renames', '-z', MAIN, commit))):
        print('[note] no test has run on this code (tools/merge.py tests --run)')
    return reasons


def push(root, args):
    failed, text = to_the_end(root, 'fetch', 'origin')
    if failed:
        print('[REFUSED] git fetch failed:\n' + text.rstrip())
        return REFUSED
    head, main = commit_of(root, args.commit or 'HEAD'), commit_of(root, MAIN)
    if not head or git(root, 'merge-base', '--is-ancestor', head, 'HEAD').returncode:
        print('[REFUSED] %s is no commit that HEAD holds' % args.commit)
        return REFUSED
    if head == main and (args.commit or not commit_of(root, 'MERGE_HEAD')):
        print('push: %s is this commit already' % MAIN)
        return 0
    reasons = ([] if args.commit else ready(root)) or why_not(root, head)
    if reasons:
        print('[REFUSED] not pushed:')
        say(reasons, 1000)
        return REFUSED
    count = out(root, 'rev-list', '--count', MAIN + '..' + head).strip()
    if args.dry_run:
        print('push: %s commits would go to %s (%s..%s)' % (count, MAIN, main[:9], head[:9]))
        return 0
    # The commit that was checked by its name, and no force: git refuses when main moved.
    failed, text = to_the_end(root, 'push', 'origin', head + ':refs/heads/main')
    if failed:
        print('[FAIL] git push:\n' + text.rstrip())
        return 1
    print('pushed %s commits to %s: %s..%s' % (count, MAIN, main[:9], head[:9]))
    return 0


def main(argv=None, root=ROOT):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('-C', dest='root', metavar='DIR', default=root)
    sub = ap.add_subparsers(dest='step', required=True)
    p = sub.add_parser('start')
    p.add_argument('branch')
    p.add_argument('--stray-ok', action='store_true')
    sub.add_parser('check')
    p = sub.add_parser('commit')
    p.add_argument('message')
    p.add_argument('--trailer', metavar='LINE', help='default: $' + TRAILER)
    p = sub.add_parser('tests')
    p.add_argument('-p', '--preset', metavar='PRESET[,PRESET]',
                   help='default: %s, an application on %s alone' % (
                       merge_tests.PRESETS, merge_tests.merge_cost.HOME))
    p.add_argument('--words')
    p.add_argument('--run', action='store_true')
    p.add_argument('--again', action='store_true', help='also what a gate passed on these files')
    p.add_argument('-j', '--jobs', type=check.positive, default=4,
                   help='compilers, then tests, at a time, for each preset')
    p = sub.add_parser('push')
    p.add_argument('commit', nargs='?')
    p.add_argument('--dry-run', action='store_true')
    sub.add_parser('look')
    a = ap.parse_args(argv)
    steps = {'start': start, 'check': check_step, 'tests': merge_tests.tests, 'push': push,
             'commit': commit_step, 'look': lambda root, _: look(root)}
    try:
        return steps[a.step](os.path.abspath(a.root), a)
    except (RuntimeError, proven.Unreadable, cmake_tests.Unsupported) as e:
        print('[FAIL] %s: %s' % (a.step, e))
        return 1
    except KeyboardInterrupt:
        print('%s: stopped; give the same command again, or git merge --abort' % a.step)
        return 130


if __name__ == '__main__':
    sys.exit(main())
