#!/usr/bin/env python3
"""What `tools/ci.sh deps` may leave out: for a change of documents alone, the steps that
read the configured linux-gcc tree and the tool tests that read no document.

  tools/ci/deps_reach.py    exits 10 after a `[skip]` line for each, or prints on a
                            `[note]` line why everything runs and exits 0

`ci.sh deps` guards every push, so it leaves something out only on that status, which no
crash gives. The change is all that is not on origin/main: committed, uncommitted and
untracked, a deleted or renamed file under its old name too. Not local main: on main before
a push the merge base with it is HEAD, and nothing would seem changed. Everything runs

  - under GitHub Actions (CI set), which checks main itself;
  - when git cannot tell what changed (no origin/main, a failed git);
  - when nothing changed: whoever checks origin/main's own commit wants it checked;
  - when any changed file is not a document (`*.md`), a mutation spec included.

DOCUMENT_TESTS are the tool tests that read the checkout's documents. Every full run checks
the list: tools/ci/unit_tests.py fails when another test opens one."""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TEXT_ONLY = 10
MAIN = 'origin/main'

DOCUMENT_TESTS = (
    'test_check_release.py',  # lists every tracked file, reads .claude/skills/
    'test_exception_flags.py',  # lists every tracked file
    'test_github_lint.py',  # reads the READMEs under tools/
    'test_hv_run.py',  # tools/hyperv/README.md
    'test_indexes.py',  # design/, plan/ and research/ whole
    'test_plan.py',  # PLAN.md and the phase files
    'test_plan_move.py',
    'test_suite_trace.py',  # the version of benchmarks/suite/contract.md
    'test_usage_guide.py',  # the usage template under .claude/skills/
)


def git(root, *args):
    """What git prints, or None when it fails."""
    p = subprocess.run(['git', *args], cwd=root, capture_output=True, text=True)
    return p.stdout if p.returncode == 0 else None


def changed(root):
    """The files that differ from where this tree left origin/main, or None when git
    cannot tell."""
    base = git(root, 'merge-base', MAIN, 'HEAD')
    if not base:
        return None
    diff = git(root, 'diff', '--name-only', '--no-renames', '-z', base.strip(), '--')
    new = git(root, 'ls-files', '--others', '--exclude-standard', '-z')
    if diff is None or new is None:
        return None
    return {f for f in (diff + new).split('\0') if f}


def runs_whole(files, env):
    """Why everything runs, or None for a change of documents alone."""
    if env.get('CI') or env.get('GITHUB_ACTIONS'):
        return 'this is a CI run'
    if files is None:
        return 'git cannot tell what changed since %s' % MAIN
    if not files:
        return 'nothing changed since %s, so this checks that commit' % MAIN
    code = sorted(f for f in files if not f.endswith('.md'))
    if code:
        return '%s changed%s' % (code[0], ' and %d more that are no documents' % (
            len(code) - 1) if len(code) > 1 else '')
    return None


def main(root=ROOT, env=os.environ):
    files = changed(root)
    why = runs_whole(files, env)
    if why:
        print('[note] deps: everything runs: ' + why)
        return 0
    reason = 'only documents changed since %s (%d)' % (MAIN, len(files))
    print('[skip] deps: the dependency rules, test labels, type-info names and CMake test '
          'names, which need the configured linux-gcc: ' + reason)
    print('[skip] deps: the tool tests, but for the %d files that read documents: %s' % (
        len(DOCUMENT_TESTS), reason))
    return TEXT_ONLY


if __name__ == '__main__':
    sys.exit(main())
