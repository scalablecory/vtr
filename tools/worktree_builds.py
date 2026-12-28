"""`tools/merge.py builds`: the build folders of which worktrees can go, and their deletion by
name.

Build folders are the folders of build/ in which ninja builds, a preset's or one of
build/standalone's. The rest of build/ stays: pictures, notes and logs that a worker left there,
which nothing makes again and which are less than a hundredth of it.

They can go when a commit made in the worktree added its self-review, origin/main holds that
commit and all others of the worktree, every change in it is committed, no rebase or the like is
open there, git has it not locked (a worker's harness does that while the worker runs) and no
process uses it. Each is asked again right before a deletion. The main checkout and the one that
this runs in always stay."""
import os
import shutil
import subprocess
import tempfile

import disk
from disk import gigabytes
import half_written
import in_use
from merge_state import MAIN, REFUSED, git, out

SELF_REVIEWS = 'plan/self-reviews/'
GOING = 'being-deleted-'  # what a folder of build/ is called whose deletion was begun


def worktrees(root):
    """{name: (directory, why git has it locked or None)} of the others, without the main
    checkout."""
    found = {}
    for block in out(root, 'worktree', 'list', '--porcelain').strip().split('\n\n')[1:]:
        lines = block.splitlines()
        directory = os.path.realpath(lines[0].removeprefix('worktree '))
        locked = [line for line in lines if line == 'locked' or line.startswith('locked ')]
        if os.path.isdir(directory) and directory != os.path.realpath(root):
            name = os.path.basename(directory)
            found[directory if name in found else name] = directory, (locked or [None])[0]
    return found


def build_folders(directory):
    """The folders of the worktree's build/ that ninja builds in, those too that lie in a folder
    with no other folders, and what a deletion left."""
    def ninja_s(path):
        return any(os.path.exists(os.path.join(path, name)) for name in half_written.TREE)

    def folders(path):
        return [e.path for e in os.scandir(path) if e.is_dir(follow_symlinks=False)]
    build = os.path.join(directory, 'build')
    if os.path.islink(build) or not os.path.isdir(build):
        return []
    found = []
    for f in folders(build):
        if ninja_s(f) or os.path.basename(f).startswith(GOING):
            found.append(f)
        elif all(map(ninja_s, folders(f))):
            found += folders(f)
    return found


def unfinished(directory):
    """What git has begun and not ended in the worktree, or None."""
    own = out(directory, 'rev-parse', '--absolute-git-dir').strip()
    return next((name for name in ('rebase-merge', 'rebase-apply', 'MERGE_HEAD', 'CHERRY_PICK_HEAD',
                                   'REVERT_HEAD', 'BISECT_LOG')
                 if os.path.exists(os.path.join(own, name))), None)


def unmerged(directory):
    """What origin/main has not: HEAD, or a branch with a commit on which HEAD has been here, for
    HEAD may stand elsewhere than the work. Or None."""
    if not holds(directory, 'HEAD'):
        return 'HEAD'
    left = set(out(directory, 'rev-list', '--branches', '--not', MAIN).split())
    for commit in out(directory, 'log', '-g', '--format=%H', 'HEAD').split():
        if commit in left:
            return out(directory, 'for-each-ref', '--contains', commit, '--count=1',
                       '--format=%(refname:short)', 'refs/heads').strip()
    return None


def self_review(directory):
    """The self-review that a commit made in this worktree added and origin/main has, or None."""
    for entry in out(directory, 'log', '-g', '--format=%H %gs', 'HEAD').splitlines():
        commit, _, did = entry.partition(' ')
        if did.startswith('commit') and holds(directory, commit):
            added = out(directory, 'show', '--format=', '--name-only', '--diff-filter=A', commit,
                        '--', SELF_REVIEWS).split()
            if added:
                return added[0].removeprefix(SELF_REVIEWS)
    return None


def holds(directory, commit):
    """Whether origin/main holds the commit."""
    return git(directory, 'merge-base', '--is-ancestor', commit, MAIN).returncode == 0


def why_stays(directory, locked, strays):
    """[why nothing of this worktree may be deleted]. `strays`: merge.py's."""
    reasons = [locked] if locked else []
    try:
        top = os.path.realpath(out(directory, 'rev-parse', '--show-toplevel').strip())
        if top != directory:  # its .git is gone, and git answers for the checkout around it
            raise RuntimeError('git takes it for a part of ' + top)
        loose, begun, left = strays(directory)[0], unfinished(directory), unmerged(directory)
        if loose:
            reasons.append('not committed: %s%s' % (
                loose[0], ' and %d more' % (len(loose) - 1) if loose[1:] else ''))
        if begun:
            reasons.append('git is not done there: ' + begun)
        if left:
            reasons.append('%s has not all of its commits: %s' % (MAIN, left))
        elif not self_review(directory):
            reasons.append('%s has no self-review of it' % MAIN)
    except RuntimeError as e:  # a broken worktree, whose state nobody knows
        reasons.append(str(e))
    users = in_use.users(directory)
    if users:
        reasons.append('in use: %s%s' % (
            users[0], ' and %d more' % (len(users) - 1) if users[1:] else ''))
    return reasons


def size(folders):
    p = subprocess.run(['du', '-sc', '--block-size=1', *folders], capture_output=True, text=True)
    return int(p.stdout.splitlines()[-1].split()[0]) if p.stdout else 0


def builds(root, args, strays):
    """The step `builds` of tools/merge.py."""
    known = worktrees(out(root, 'rev-parse', '--show-toplevel').strip())
    if args.delete:
        return max(delete(name, known.get(name), strays) for name in args.delete)
    rows = []
    for name, (directory, locked) in known.items():
        try:
            folders = build_folders(directory)
        except OSError as e:
            rows.append((False, 0, name, str(e)))
            continue
        if folders:
            why = why_stays(directory, locked, strays)
            rows.append((not why, size(folders), name, '; '.join(why) or self_review(directory)))
    for goes, held, name, why in sorted(rows, reverse=True):
        print('%s %9s  %s  %s' % ('can go' if goes else 'stays ', gigabytes(held), name, why))
    free, which = disk.free(root)
    print('%s of %s can go: tools/merge.py builds --delete NAME...; %s has %s free' % (
        gigabytes(sum(r[1] for r in rows if r[0])), gigabytes(sum(r[1] for r in rows)), which,
        gigabytes(free)))
    return 0


def delete(name, worktree, strays):
    def refused(why):
        print('[REFUSED] %s stays: %s' % (name, '; '.join(why)))
        return REFUSED
    if not worktree:
        return refused(['there is no other worktree of this name'])
    try:
        folders = build_folders(worktree[0])
        held = size(folders) if folders else 0  # takes seconds, so before the question
        why = why_stays(*worktree, strays)
        if why:
            return refused(why)
        # Each out of its place first: what is left when this is stopped is no build of
        # anybody's, and has a name by which the next run finds it.
        going, moved = [], []
        for folder in folders:
            going.append(folder)
            if not os.path.basename(folder).startswith(GOING):
                going[-1] = tempfile.mkdtemp(prefix=GOING, dir=os.path.join(worktree[0], 'build'))
                moved.append((os.path.join(going[-1], os.path.basename(folder)), folder))
                os.rename(folder, moved[-1][0])
        users = [user for folder in going for user in in_use.users(folder)]
        if users:  # who came after the question; what comes from now on finds no folder
            for now, before in moved:
                os.rename(now, before)
                os.rmdir(os.path.dirname(now))
            return refused(['in use: ' + users[0]])
        for folder in going:
            shutil.rmtree(folder)  # which follows no link
    except OSError as e:
        print('[FAIL] %s: not all of it is deleted: %s' % (name, e))
        return 1
    print('deleted %d build folders of %s, %s' % (len(folders), name, gigabytes(held)))
    return 0
