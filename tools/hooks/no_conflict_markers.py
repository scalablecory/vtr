#!/usr/bin/env python3
"""PreToolUse hook for Bash: refuse a commit (or a rebase, merge or cherry-pick that
continues into one) while the files it would record hold merge conflict markers.

A refused Edit issued in parallel with `git rebase --continue` once committed `<<<<<<<`
lines (review 2026-12-09, L6.9). `git diff --check` reports leftover markers; this hook
runs it on what the command would commit (the index, or the work tree for `commit -a`)
and exits 2 with the report.

Run `tools/hooks/no_conflict_markers.py --self-test` after changing the patterns.
"""
import json
import os
import re
import subprocess
import sys

COMMITS = re.compile(r'\bgit\s+(?:-C\s+\S+\s+)?(?:commit(?![-\w])|(?:rebase|merge|cherry-pick|revert|am)\s+'
                     r'--continue\b)')
ALL = re.compile(r'\bgit\s+(?:-C\s+\S+\s+)?commit\b[^;&|]*\s(?:-[A-Za-z]*a[A-Za-z]*|--all)\b')
# `git add F && git commit` in one command: the hook runs before the add, so the index
# does not yet hold what will be committed. Check the work tree against HEAD instead
# (2026-12-13: a lone `<<<<<<< HEAD` was committed that way).
ADD = re.compile(r'\bgit\s+(?:-C\s+\S+\s+)?add\b')
CD = re.compile(r'(?:^|[;&|(]\s*|&&\s*)cd\s+(["\']?)([^\s"\';&|)]+)\1')
GIT_C = re.compile(r'\bgit\s+-C\s+(\S+)')


def where(cmd, cwd):
    """The directory git runs in: `git -C DIR`, else the last `cd DIR`, else cwd."""
    m = GIT_C.search(cmd)
    if m:
        return os.path.join(cwd, os.path.expanduser(m.group(1)))
    for m in CD.finditer(cmd[:COMMITS.search(cmd).start()]):
        d = os.path.expanduser(m.group(2))
        if d.startswith('$'):
            return cwd
        cwd = os.path.join(cwd, d)
    return cwd


def markers(cmd, cwd):
    """The conflict-marker lines `git diff --check` reports for what `cmd` would commit."""
    if not COMMITS.search(cmd):
        return []
    d = where(cmd, cwd)
    commit_at = COMMITS.search(cmd).start()
    whole_tree = ALL.search(cmd) or ADD.search(cmd[:commit_at])
    args = ['git', 'diff', '--check'] + (['HEAD'] if whole_tree else ['--cached'])
    try:
        p = subprocess.run(args, cwd=d, capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired):
        return []
    return [l for l in p.stdout.splitlines() if 'conflict marker' in l]


SELF_TEST = [  # (command, is a commit?, adds -a?)
    ("git commit -m 'x'", True, False),
    ("git add a && git commit -am 'x'", True, True),
    ("git commit --all -m x", True, True),
    ("git -C ../wt commit -m x", True, False),
    ("GIT_EDITOR=true git rebase --continue", True, False),
    ("git merge --continue", True, False),
    ("git log --oneline -3", False, False),
    ("echo 'git commit' is how", True, False),  # conservative: a check that finds nothing
    ("git commit-tree abc", False, False),
]

ADD_TEST = [  # (command, does a `git add` run before the commit?)
    ("git add plan/x.md && git commit -q --no-edit", True),
    ("git commit -m x && git add y", False),
    ("git -C ../wt add f && git -C ../wt commit -m x", True),
    ("git commit -m x", False),
]


def main() -> int:
    if len(sys.argv) > 1 and sys.argv[1] == '--self-test':
        bad = [c for c, commit, a in SELF_TEST
               if bool(COMMITS.search(c)) != commit or bool(ALL.search(c)) != a]
        for c, staged_first in ADD_TEST:
            m = COMMITS.search(c)
            if bool(m and ADD.search(c[:m.start()])) != staged_first:
                bad.append(c)
        for c in bad:
            print(f'[FAIL] {c!r}')
        print('[ok] hook self-test' if not bad else f'{len(bad)} failed')
        return 1 if bad else 0
    try:
        data = json.load(sys.stdin)
    except ValueError:
        return 0
    if data.get('tool_name') != 'Bash':
        return 0
    cmd = data.get('tool_input', {}).get('command', '')
    found = markers(cmd, data.get('cwd') or os.getcwd())
    if found:
        print('Blocked by tools/hooks/no_conflict_markers.py: the commit would record merge '
              'conflict markers:\n  ' + '\n  '.join(found[:10]) +
              '\nResolve them (Read, then Edit), `git add` the files, and run the command '
              'again, one step at a time.', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
