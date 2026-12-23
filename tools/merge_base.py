"""The commit a branch left main at: what `check.py gate` and `footprint.py diff` compare a
branch with. Main is `main` or `origin/main`, whichever merge base with HEAD is the later: a
checkout that only fetches has an old `main`, whose merge base would count what the branch
merged from origin as the branch's own changes."""
import subprocess

MAINS = ('main', 'origin/main')


def git(root, *args):
    return subprocess.run(['git', '-C', root, *args], capture_output=True, text=True)


def with_main(root):
    """(full commit id, the main it is the merge base with), or (None, None) when there is
    no main to compare with."""
    best = None, None
    for main in MAINS:
        found = git(root, 'merge-base', main, 'HEAD')
        sha = found.stdout.strip()
        # Both are ancestors of HEAD; the later one has the other among its ancestors.
        if found.returncode == 0 and (best[0] is None or git(
                root, 'merge-base', '--is-ancestor', best[0], sha).returncode == 0):
            if sha != best[0]:
                best = sha, main
    return best


def is_ancestor(root, rev):
    """Whether `rev` is HEAD or one of its ancestors."""
    return git(root, 'merge-base', '--is-ancestor', rev, 'HEAD').returncode == 0
