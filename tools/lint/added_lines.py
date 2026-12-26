#!/usr/bin/env python3
"""The lines that a change adds, whatever the file:

    tools/lint/added_lines.py REV     those of the working tree since the commit REV

Names white space at a line's or a file's end and conflict markers (`git diff --check`), paths of
your home directory, and files still in conflict. White space in a fuzz corpus counts as input,
and an empty context line of a *.patch is a space. What a merge brings that is not committed yet
is not the merger's, and is left alone.
A file that git does not track yet is not read: stage it first. Exit: 1 when it named one."""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import merge_base  # noqa: E402


def git(root, *args):
    p = subprocess.run(['git', *args], cwd=root, capture_output=True, text=True, errors='replace')
    if p.returncode and p.stderr:
        sys.exit('added_lines: ' + p.stderr.strip())
    return p.stdout


def look(root, base):
    """[what is wrong] in the lines added since `base`."""
    # Conflict markers count in every file, white space not in a corpus or a patch.
    bad = [line for line in git(root, 'diff', '--check', base).splitlines()
           if 'conflict marker' in line]
    bad += [line for line in git(root, 'diff', '--check', base, '--', '.',
                                 ':(exclude,glob)**/fuzz/**',
                                 ':(exclude,glob)**/*.patch').splitlines()
            if not line.startswith('+') and 'conflict marker' not in line]
    home = os.path.expanduser('~').rstrip('/') + '/'
    path = None
    for line in git(root, 'diff', '--unified=0', '--no-color', base).splitlines():
        if line.startswith('+++ '):
            path = line[4:].removeprefix('b/')
        elif line.startswith('+') and home in line and len(home) > 2:
            bad.append('%s: a path of your home directory: %s' % (path, line[1:].strip()[:80]))
    unmerged = {e.split('\t', 1)[1] for e in git(root, 'ls-files', '-u', '-z').split('\0') if e}
    return bad + ['%s: still in conflict' % f for f in sorted(unmerged)]


def own(root, base):
    """look(), without the lines that a merge not committed yet brings: each names its place in the
    working tree, so one that the change adds to both sides is in both answers."""
    found = look(root, base)
    if found and merge_base.merging(root):
        new_there = set(look(root, 'MERGE_HEAD'))
        found = [line for line in found if line in new_there]
    return found


if __name__ == '__main__':
    if len(sys.argv) != 2 or sys.argv[1].startswith('-'):
        print(__doc__)
        sys.exit(2)
    FOUND = own(os.getcwd() if os.path.exists('.git') else ROOT, sys.argv[1])
    print('\n'.join(FOUND))
    sys.exit(bool(FOUND))
