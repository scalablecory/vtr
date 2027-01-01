#!/usr/bin/env python3
"""The checks to run before a commit, at the same time, with one exit status:

    tools/commit_checks.py --message FILE && git commit -F FILE
    tools/commit_checks.py && git commit ...
    tools/commit_checks.py --commit FILE [--amend] [PATH...]
    tools/commit_checks.py --since REV      the branch's change since it left REV
    tools/commit_checks.py --all            every check, whatever changed

With --message the message is looked at first, and nothing runs when git would not take the file,
when it does not end with a Co-Authored-By line, or when it has the subject of the branch's last
commit (merges aside): the text of that one, most likely, as the new one was not written.
--commit looks at it too, refuses a file last written before that commit was made (it is the text
of another one: write it again), and commits when every check passed: the changes of the PATHs
(files or directories, new and deleted files included) and nothing else, or without one what is
staged.
The mutation specs are then checked as the commit will hold them, in a checkout of that (4 s
more), so an unfinished item's entries do not refuse a finished one's commit. The other checks
still read the whole tree: two commits can come from one state of it, and a part that needs the
rest is not noticed.

With --amend that goes into the last commit, whose whole message FILE is then, with the old
subject or another; without a PATH and with nothing staged the message alone changes. All that
the commit will hold is checked, so what differs from the one before it. One that origin/main
has is refused.

The change is what differs from HEAD (staged, unstaged and untracked files, a deleted or
renamed file under its old name too). Each check has a line as soon as it ends:

    [ok] or [FAIL]   it ran; a failed one's whole output follows, as a block, and so do the
                     [note] lines of one that passed
    [skip]           those that read none of the changed files, in one line

Ten seconds after the first failure the checks that still run are ended, and named: the tool
tests take a minute, and are of no use before the repair. -k waits for all.

  plan         tools/plan.py check
  docs         tools/check-deps/docs_check.py    always: a removed file breaks any link
  indexes      tools/indexes.py check
  decisions    tools/decisions.py check          always: any file may cite a record
  py_lint      tools/lint/py_lint.py --changed
  check-spec   tools/mutate.py --check-spec --changed    but for a change of documents alone:
                                                 the specs changed, those that quote a
                                                 changed file, and those whose test or
                                                 case it renamed; every spec after a
                                                 change to cmake/ or tools/mutate
  mutants      tools/mutants_build.py            the mutants of a changed mutation spec's new
                                                 entries compile, and of the old ones within 5
                                                 lines of a change; after 30 s the others are
                                                 named as not known to
  usage       tools/usage/usage.py check
  lines        tools/lint/added_lines.py         always: white space, conflict markers and
                                                 paths of your home directory in added lines
  deps         tools/check-deps/check_deps.py    for C++ and CMake files: what each library
                                                 includes and names, and a changed .cpp that
                                                 nothing builds
  release      tools/check-release/check_release.py --of    the release step of each component
                                                 that has a changed public header: a sentence
                                                 on ownership, a hazard's name, the guide
  boards       tools/boards.py check             the board pages, for code of a component; a
                                                 change of the plan alone leaves it to deps
  tool-tests   tools/tool_tests.py --of          the tests that import or name a changed
                                                 tool; one that reaches it through another
                                                 tool runs only in `ci.sh deps`. A test that
                                                 takes ten times its usual time is ended

Everything runs when git cannot tell what changed, or when nothing did. The checks read the
working tree: a [note] says when a commit of what is staged would hold less. No ctest test
runs here, nor does the C++ lint (`tools/check.py lint`); `tools/ci.sh deps` before a report
runs these checks and the rest.

While tools/mutate.py runs in this checkout, or has left a mutant in it, nothing is checked:
what is staged then may be a mutant, and the checks would read one.

Exit: 0 all passed (and committed), 1 one failed or git did not commit, 2 a usage error (an
unknown REV, nothing to commit), a message that is no good or that refusal."""
import argparse
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
import contextlib
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
from mutate import held  # noqa: E402

GRACE = 10  # seconds


def under(*prefixes):
    return lambda f: f.startswith(prefixes)


def for_every_spec(f):
    """Whether a change of `f` may make any mutation spec stale, or changes how one is checked;
    of another file `mutate.py --check-spec --changed` finds the specs."""
    return f in ('CMakeLists.txt', 'CMakePresets.json') or f.endswith('.cmake') or \
        under('cmake/', 'tools/mutate', 'tools/cmake_tests.py', 'tools/cmake_kept.py')(f)


def shows_usage(f):
    """Whether `f` is a usage guide or its index, the root README, an example one may show, or
    what says which components there are."""
    return f.endswith(('USAGE.md', 'CMakeLists.txt')) or '/examples/' in f or \
        f == 'README.md' or under('tools/run', 'cmake/', 'plan/phase-12l', 'tools/usage/',
                                  'tools/plan', 'tools/generated_block.py')(f)


def for_tool_tests(f):
    """Whether a tool's test may read the file `f`; what a document of the checkout says is
    for `ci.sh deps`, and a spec is no test's input."""
    return f.startswith(('tools/', 'cmake/')) and not f.endswith(('.md', '_mutations.json')) \
        or f.endswith('.py')


COMPONENTS = under('libraries/', 'hal/', 'platforms/', 'examples/', 'benchmarks/suite/')


def is_cxx(f):
    """Whether tools/check-deps reads `f`."""
    return f.endswith(('.hpp', '.cpp', '.h', '.inc', '.cmake', 'CMakeLists.txt')) or \
        under('tools/check-deps/', 'cmake/', 'tools/cmake_tests.py', 'tools/cmake_kept.py')(f)


def shows_on_boards(f):
    """Whether a board page may say something else after a change of `f`."""
    return COMPONENTS(f) and not f.endswith('.md') or \
        under('platforms/support/', 'tools/boards.py', 'cmake/')(f)


# (name, the command, whether a changed file is one that the check reads). A command's {rev}
# is what the change is counted from, and its last word {files} or {of} stands for the files it
# reads, after `--of` for {of}, or for nothing when everything runs.
CHECKS = (
    ('plan', ['tools/plan.py', 'check'],
     under('PLAN.md', 'plan/', 'tools/plan', 'tools/generated_block.py')),
    ('docs', ['tools/check-deps/docs_check.py'], lambda f: True),
    ('indexes', ['tools/indexes.py', 'check'],
     under('plan/', 'design/', 'research/', 'tools/indexes.py', 'tools/plan',
           'tools/generated_block.py')),
    ('decisions', ['tools/decisions.py', 'check'], lambda f: True),
    ('py_lint', ['tools/lint/py_lint.py', '--changed', '{rev}'],
     lambda f: f.endswith('.py')),
    ('check-spec', ['tools/mutate.py', '--check-spec'], lambda f: not f.endswith('.md')),
    ('mutants', ['tools/mutants_build.py', '{rev}', '{of}'],
     lambda f: f.endswith(('mutations.json', '.hpp', '.cpp', '.h', '.py')) and
     not f.startswith('plan/')),
    ('usage', ['tools/usage/usage.py', 'check'], shows_usage),
    ('lines', ['tools/lint/added_lines.py', '{rev}'], lambda f: True),
    ('deps', ['tools/check-deps/check_deps.py', '--commit', '{files}'], is_cxx),
    ('release', ['tools/check-release/check_release.py', 'build/linux-gcc', '{of}'],
     lambda f: '/include/' in f and f.endswith(('.hpp', '.h')) and
     f.startswith(('libraries/', 'hal/', 'platforms/'))),
    ('boards', ['tools/boards.py', 'check'], shows_on_boards),
    ('tool-tests', ['tools/tool_tests.py', '{of}'], for_tool_tests),
)
OF_SPECS = ('check-spec', 'mutants')  # of a commit of a part, these two read that part alone


def git(root, *args):
    """What git prints, or None when it fails."""
    p = subprocess.run(['git', *args], cwd=root, capture_output=True, text=True)
    return p.stdout if p.returncode == 0 else None


def names(out):
    return {f for f in out.split('\0') if f}


def changed(root, base):
    """The files that differ from the commit `base`, or None when git cannot tell."""
    diff = git(root, 'diff', '--name-only', '--no-renames', '-z', base, '--')
    new = git(root, 'ls-files', '--others', '--exclude-standard', '-z')
    return None if diff is None or new is None else names(diff) | names(new)


def not_staged(root):
    """The changed files whose content in the tree is not what `git commit` would take."""
    return names((git(root, 'diff', '--name-only', '-z') or '') +
                 (git(root, 'ls-files', '--others', '--exclude-standard', '-z') or ''))


def run(cmd, root, running=None, env=None):
    """(exit status, output, seconds). The process is in `running`, a set, meanwhile."""
    start = time.monotonic()
    with subprocess.Popen([sys.executable, *cmd], cwd=root, env=env, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors='replace',
                          start_new_session=running is not None) as p:
        if running is not None:
            running.add(p)
        out = p.communicate()[0]
        if running is not None:
            running.discard(p)
    return p.returncode, out, time.monotonic() - start


def end(running, wait=5):
    """Ends the processes of `running` with all that they started: as ^C does, so that they take
    their temporary files away, and for good after `wait` seconds."""
    for sign in (signal.SIGINT, signal.SIGKILL):
        for p in list(running):
            with contextlib.suppress(ProcessLookupError):
                os.killpg(p.pid, sign)
        until = time.monotonic() + wait
        while running and time.monotonic() < until:
            time.sleep(0.05)


def run_all(todo, root, whole, places=None):
    """Runs the checks `todo`, {name: command}, side by side and prints each as it ends, a failed
    one with its output. GRACE seconds after the first failure the others are ended, but with
    `whole`. `places`: {name: (directory, environment)} of those that do not run in `root`.
    Returns the names of those that failed."""
    failed, running, until, places = [], set(), None, places or {}
    with ThreadPoolExecutor(len(todo) or 1) as pool:
        left = {}
        for name, cmd in todo.items():
            where, env = places.get(name, (root, None))
            left[pool.submit(run, cmd, where, running, env)] = name
        try:
            while left:
                ended = wait(left, until and max(0, until - time.monotonic()),
                             FIRST_COMPLETED).done
                if not ended:
                    print('[note] ended %g s after the first failure, so not known: %s (-k waits '
                          'for all)' % (GRACE, ', '.join(left.values())))
                    break
                for job in sorted(ended, key=lambda j: list(left).index(j)):
                    name = left.pop(job)
                    tell(name, todo[name], *job.result())
                    if job.result()[0]:
                        failed.append(name)
                        until = until or (None if whole else time.monotonic() + GRACE)
        finally:
            end(running)
    return failed


def tell(name, cmd, status, out, seconds):
    print('%s %s  %.1f s' % ('[FAIL]' if status else '[ok]', name, seconds))
    if status:
        print('==> %s: %s\n%s\n==> end of %s' % (name, ' '.join(cmd), out.rstrip(), name))
    else:
        print(''.join('    %s\n' % line for line in out.splitlines()
                      if line.startswith('[note]')), end='')
    sys.stdout.flush()


def bad_message(path, root, before='HEAD', fresh=False):
    """Why `git commit -F path` would fail, make a commit without its attribution or repeat the
    subject of the last commit of the branch up to `before`, or None. With `fresh` also when the
    file is older than that commit."""
    try:
        written = int(os.stat(path).st_mtime)  # git keeps whole seconds
        with open(path, encoding='utf-8') as f:
            text = f.read().strip()
    except (OSError, ValueError) as e:
        return 'cannot be read: %s' % e
    if not text:
        return 'is empty'
    trailers = re.split(r'\n\s*\n', text)[-1].splitlines()  # another may follow the attribution
    if not (all(re.match(r'[\w-]+: \S', t) for t in trailers)
            and any(re.match(r'co-authored-by: ', t, re.I) for t in trailers)):
        return 'does not end with a Co-Authored-By line'
    subject = ' '.join(re.split(r'\n\s*\n', text)[0].split())  # its first paragraph, as git has it
    made, *last = (git(root, 'log', '-1', '--first-parent', '--no-merges', '--format=%ct %h %s',
                       before) or '0').split()
    if last[1:] == subject.split():
        return 'has the subject of the commit before, %s: write the new one\'s text into it' % (
            ' '.join(last))
    if fresh and written < int(made):
        return 'is older than the commit before, %s: write this one\'s text into it' % (
            ' '.join(last))
    return None


def not_to_amend(root):
    """Why the last commit cannot be made again, or None."""
    if git(root, 'rev-parse', '--verify', 'HEAD~') is None:
        return 'there is no commit before the last one'
    if git(root, 'merge-base', '--is-ancestor', 'HEAD', 'origin/main') is not None:
        return 'the last commit is in origin/main already: make a new one'
    return None


def nothing_to_commit(root, paths, amend=False):
    """Why a commit of `paths`, or of what is staged, would hold nothing of one of them, or None.
    To `amend` one its message is enough."""
    if not paths:
        return None if amend or git(root, 'diff', '--cached', '--name-only') else \
            'nothing is staged, and no PATH is given'
    for path in paths:
        if not git(root, 'status', '--porcelain', '--untracked-files=all', '--', path):
            return '%s has no change' % path
    return None


def commit(root, message, paths, amend=False):
    """Commits `paths`, or what is staged, or puts it into the last commit; whether git did."""
    message = os.path.abspath(message)
    # `git add` refuses a path of which nothing is left, not even in the index: `git rm` was there.
    there = [p for p in paths if git(root, 'ls-files', '-co', '--exclude-standard', '--', p)]
    for cmd in ([['add', '-A', '--', *there]] if there else []) + \
            [['commit', *(['--amend'] if amend else []), '-F', message,
              *(['--', *paths] if paths else [])]]:
        p = subprocess.run(['git', *cmd], cwd=root, capture_output=True, text=True)
        if p.returncode:
            print('[FAIL] git %s: %s' % (cmd[0], (p.stdout + p.stderr).rstrip()))
            return False
    held_files = names(git(root, 'show', '--format=', '--name-only', '-z', 'HEAD') or '')
    left = len(changed(root, 'HEAD') or ())
    print('[ok] %s %s: %d file(s)%s' % (
        'amended to' if amend else 'committed',
        (git(root, 'log', '-1', '--format=%h %s') or '').strip(), len(held_files),
        '; %d changed file(s) are left' % left if left else ''))
    return True


@contextlib.contextmanager
def as_committed(root, paths, base):
    """A directory with the files as a commit of `paths`, or of what is staged, would hold them,
    the environment in which git takes it for the checkout, and the files that differ there
    from `base`, the commit before it."""
    with tempfile.TemporaryDirectory(prefix='vtr-commit-') as d:
        tree, index = os.path.join(d, 'tree'), os.path.join(d, 'index')
        shutil.copyfile(os.path.join(root, git(root, 'rev-parse', '--git-path', 'index').strip()),
                        index)
        env = dict(os.environ, GIT_INDEX_FILE=index)
        for cmd in ([['read-tree', 'HEAD'], ['add', '-A', '--', *paths]] if paths else []) + \
                [['checkout-index', '-a', '--prefix=%s/' % tree]]:
            subprocess.run(['git', *cmd], cwd=root, env=env, check=True)
        taken = subprocess.run(['git', 'diff', '--cached', '--name-only', '--no-renames', '-z',
                                base], cwd=root, env=env, check=True, capture_output=True,
                               text=True).stdout
        env.update(GIT_WORK_TREE=tree,
                   GIT_DIR=git(root, 'rev-parse', '--absolute-git-dir').strip())
        yield tree, env, names(taken)


def not_in_commit(root, paths):
    """The changed files, or parts of one, that a commit of `paths` or of what is staged leaves."""
    if not paths:
        return not_staged(root)
    mine = names(git(root, 'diff', '--name-only', '--no-renames', '-z', 'HEAD', '--', *paths) or
                 '') | names(git(root, 'ls-files', '--others', '--exclude-standard', '-z', '--',
                                 *paths) or '')
    return changed(root, 'HEAD') - mine


def main(argv=None, root=ROOT, checks=CHECKS):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--since', metavar='REV', default='HEAD')
    ap.add_argument('--all', action='store_true')
    ap.add_argument('--message', metavar='FILE')
    ap.add_argument('--commit', metavar='FILE')
    ap.add_argument('--amend', action='store_true')
    ap.add_argument('-k', '--keep-going', action='store_true')
    ap.add_argument('paths', nargs='*', metavar='PATH')
    a = ap.parse_args(argv)
    if a.paths and a.commit is None:
        ap.error('a PATH goes with --commit FILE')
    if a.commit is not None and (a.message is not None or a.since != 'HEAD'):
        ap.error('--commit takes neither --message nor --since')
    message = a.message if a.commit is None else a.commit
    if a.amend:
        if message is None or a.since != 'HEAD':
            ap.error('--amend goes with --commit FILE or --message FILE, without --since')
        why = not_to_amend(root)
        if why:
            print('[FAIL] --amend: %s; nothing was checked' % why)
            return 2
        a.since = 'HEAD~'
    why = message is not None and bad_message(
        message, root, a.since if a.amend else 'HEAD', a.commit is not None)
    if why:
        print('[FAIL] the message file %s %s; nothing was checked' % (message, why))
        return 2
    why = held.refusal(root, held.COMMIT)
    if why:
        print(why)
        return 2
    why = a.commit is not None and nothing_to_commit(root, a.paths, a.amend)
    if why:
        print('[FAIL] %s; nothing was checked' % why)
        return 2
    base = git(root, 'merge-base', a.since, 'HEAD')
    if base is None:
        ap.error('--since: git finds no merge base of %s and HEAD' % a.since)
    base = base.strip()
    files = changed(root, base)
    whole = a.all or not files
    rest = not_in_commit(root, a.paths) if a.commit is not None and not whole else ()
    with contextlib.ExitStack() as stack:
        of_spec, places = files, {}  # what the checks of the mutation specs read, and where
        if any(map(dict((c[0], c[2]) for c in checks)['check-spec'], rest)):
            tree, env, of_spec = stack.enter_context(as_committed(root, a.paths, base))
            places['check-spec'] = tree, env
            print('[note] the mutation specs are checked as the commit holds them, without %d '
                  'changed file(s) that are not in it' % len(rest))
        read_by = {name: of_spec if name in OF_SPECS else files for name, _, _ in checks}
        todo = {name: [w.replace('{rev}', base) for w in cmd] for name, cmd, reads in checks
                if whole or any(map(reads, read_by[name]))}
        if 'check-spec' in todo and not whole and not any(map(for_every_spec, of_spec)):
            todo['check-spec'] += ['--changed', base]
        for name, _, reads in checks:
            if name in todo and todo[name][-1] in ('{files}', '{of}'):
                of = ['--of'] if todo[name][-1] == '{of}' else []
                todo[name][-1:] = [] if whole else [*of, *sorted(filter(reads, read_by[name]))]
        skipped = [name for name, _, _ in checks if name not in todo]
        if skipped:
            print('[skip] no file that they read changed: %s' % ', '.join(skipped), flush=True)
        failed = run_all(todo, root, a.keep_going, places)
    if failed:
        print('failed: ' + ', '.join(failed))
    if a.commit is not None:
        if failed:
            print('[note] nothing was committed')
            return 1
        why = held.refusal(root, why=held.COMMIT)  # a mutation run may have begun meanwhile
        if why:
            print(why)
            return 2
        return 0 if commit(root, a.commit, a.paths, a.amend) else 1
    rest = not_staged(root)
    if rest and (a.amend or a.since == 'HEAD'):
        print('[note] %d changed file(s) not staged, and checked all the same: %s%s' % (
            len(rest), ', '.join(sorted(rest)[:3]), ', ...' if len(rest) > 3 else ''))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
