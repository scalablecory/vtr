#!/usr/bin/env python3
"""Whether `tools/ci.sh deps` passed on this very tree, so that `check.py gate` need not
run it again (a worker's gate came right after a deps, some two minutes each time).

  tools/ci/deps_passed.py tree         prints the tree's state, before a run
  tools/ci/deps_passed.py record TREE  after a pass: notes it, unless the state is no longer
                                       TREE (a file edited while deps ran)

The state is what the checks read: the content and mode of every file git does not ignore,
which of them git does not know yet, where main and origin/main are and where this branch
left them, and Python. A commit of the same files changes none of it. With the pass goes
which build trees were configured, and when: deps reads them, and configures linux-gcc
itself, so they are noted at the end. A pass counts for a day, and never under CI.

Not seen: a file git ignores that a tool test reads, another program on PATH."""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
A_DAY = 24 * 3600


def note(root):
    return os.path.join(root, 'build', 'ci-state', 'deps-passed.json')


def git(root, *args, **env):
    """What git prints; CalledProcessError when it fails."""
    return subprocess.run(['git', *args], cwd=root, capture_output=True, text=True, check=True,
                          env=dict(os.environ, **env)).stdout


def commit(root, *args):
    """The commit that git names, or '' (a clone with no main)."""
    try:
        return git(root, *args).strip()
    except subprocess.CalledProcessError:
        return ''


def tree(root):
    """The state of the files as one word."""
    with tempfile.TemporaryDirectory() as tmp:
        # The working tree as git would commit it, through an index of our own; a copy of
        # the real one spares git reading the files that did not change. With its time: git
        # reads again a file written in the same instant as the index, or later.
        index = os.path.join(tmp, 'index')
        real = git(root, 'rev-parse', '--git-path', 'index').strip()
        if os.path.exists(os.path.join(root, real)):
            shutil.copy2(os.path.join(root, real), index)
        git(root, 'add', '-A', GIT_INDEX_FILE=index)
        files = git(root, 'write-tree', GIT_INDEX_FILE=index).strip()
    parts = [files, git(root, 'ls-files', '--others', '--exclude-standard', '-z'), sys.version]
    for main in ('main', 'origin/main'):
        parts += [commit(root, 'rev-parse', '-q', '--verify', main),
                  commit(root, 'merge-base', main, 'HEAD')]
    return hashlib.sha256('\n'.join(parts).encode()).hexdigest()


def configured(root):
    """[[build tree, when it was configured, the size of its build.ninja]]."""
    out = []
    build = os.path.join(root, 'build')
    for name in sorted(os.listdir(build)) if os.path.isdir(build) else ():
        try:
            st = os.stat(os.path.join(build, name, 'build.ninja'))
        except OSError:
            continue
        out.append([name, st.st_mtime_ns, st.st_size])
    return out


def record(root, before):
    """Notes a pass at the state `before`; False when the files have changed since."""
    if tree(root) != before:
        return False
    os.makedirs(os.path.dirname(note(root)), exist_ok=True)
    with open(note(root) + '.tmp', 'w') as f:
        json.dump({'tree': before, 'configured': configured(root), 'at': time.time()}, f)
    os.replace(note(root) + '.tmp', note(root))
    return True


def passed(root=ROOT, env=os.environ):
    """When deps passed on this tree, as HH:MM, or None."""
    if env.get('CI') or env.get('GITHUB_ACTIONS'):
        return None
    try:
        with open(note(root)) as f:
            was = json.load(f)
        if not 0 <= time.time() - was['at'] < A_DAY or was['configured'] != configured(root) \
                or was['tree'] != tree(root):
            return None
        return time.strftime('%H:%M', time.localtime(was['at']))
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError):
        return None


def main(argv, root=ROOT):
    if argv == ['tree']:
        print(tree(root))
        return 0
    if argv[:1] == ['record'] and len(argv) == 2:
        if not record(root, argv[1]):
            print('deps: files changed while it ran: a gate will run it again')
        return 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
