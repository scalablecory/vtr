#!/usr/bin/env python3
"""PreToolUse hook for Bash: refuse a git command that stages, commits or stashes in a
checkout while tools/mutate.py has a mutant in one of its files, or a killed run left one.

`git add` takes the mutant that is in the file, and the file is whole again a moment later.
tools/commit_checks.py refuses for the same reason (tools/mutate/held.py decides for both),
but a plain `git commit` does not go through it. The owner allowed the hook on 2026-12-25.

What git command it is, and where it runs, is read from the command's text: a directory in
a variable is taken for the current one. Tests: tools/tests/test_no_commit_beside_mutant.py.
"""
import json
import os
import re
import subprocess
import sys

# A `git` where a command starts, so that one named in a message or a search is none.
GIT = re.compile(
    r'(?:^|[;&|(\n]|\b(?:then|do|else)\s)\s*(?:\w+=\S*\s+)*(?:nice\s+)?git'
    r'(?P<options>(?:\s+-[Cc]\s+\S+)*)\s+'
    r'(?:(?:add|commit|rm|mv)(?![-\w])|stash(?!\s+(?:list|show|drop)\b)(?![-\w])|'
    r'(?:rebase|merge|cherry-pick|revert|am)\s+--continue\b)')
CD = re.compile(r'(?:^|[;&|(\n])\s*cd\s+(["\']?)([^\s"\';&|)]+)\1')
GIT_C = re.compile(r'\s-C\s+(\S+)')


def directories(cmd, cwd):
    """The directory of each git command in `cmd` that stages, commits or stashes."""
    out = []
    for git in GIT.finditer(cmd):
        steps = [m.group(2) for m in CD.finditer(cmd[:git.start() + 1])]
        steps += [m.group(1).strip('"\'') for m in GIT_C.finditer(git.group('options'))]
        d = cwd
        for step in steps:
            if '$' not in step:
                d = os.path.join(d, os.path.expanduser(step))
        out.append(d)
    return out


def checkout(directory):
    """The root of the checkout that holds `directory`, or None."""
    try:
        p = subprocess.run(['git', 'rev-parse', '--show-toplevel'], cwd=directory,
                           capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return p.stdout.strip() if p.returncode == 0 else None


def refusal(cmd, cwd):
    """Why `cmd` may not run now, or None."""
    found = directories(cmd, cwd)
    if not found:
        return None
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'mutate'))
    import held
    for root in {checkout(d) for d in found} - {None}:
        why = held.refusal(root, held.COMMIT)
        if why:
            return why
    return None


def main() -> int:
    try:
        data = json.load(sys.stdin)
    except ValueError:
        return 0
    if data.get('tool_name') != 'Bash':
        return 0
    why = refusal(data.get('tool_input', {}).get('command', ''), data.get('cwd') or os.getcwd())
    if why:
        print('Blocked by tools/hooks/no_commit_beside_mutant.py: ' + why, file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
