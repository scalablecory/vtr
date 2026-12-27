"""The commit a branch left main at: what `check.py gate`, `footprint.py diff` and `insn.py
--base-rev` compare a branch with. Main is `main` or `origin/main`, whichever merge base with
HEAD is the later: a checkout that only fetches has an old `main`, whose merge base would
count what the branch merged from origin as the branch's own changes."""
import subprocess

MAINS = ('main', 'origin/main')


def git(root, *args):
    return subprocess.run(['git', '-C', root, *args], capture_output=True, text=True)


def is_ancestor(root, rev, of='HEAD'):
    """Whether `rev` is the commit `of` or one of its ancestors."""
    return git(root, 'merge-base', '--is-ancestor', rev, of).returncode == 0


def merging(root):
    """Whether a merge is begun and not committed: MERGE_HEAD is then what it brings."""
    return git(root, 'rev-parse', '--verify', '--quiet', 'MERGE_HEAD').returncode == 0


def unmerged(root):
    """The files that a merge, a rebase or a stash left in conflict, sorted."""
    found = git(root, 'diff', '--name-only', '--no-relative', '--diff-filter=U', '-z')
    return sorted({f for f in found.stdout.split('\0') if f})


def behind(root):
    """The line that says how far origin/main, as last fetched, is ahead of HEAD: what a branch
    has not merged may make its gate say something else on main. None without an origin/main."""
    found = git(root, 'rev-list', '--count', 'HEAD..origin/main')
    if found.returncode:
        return None
    return 'origin/main, as last fetched, is %s commit(s) ahead of this branch' % (
        found.stdout.strip())


def with_main(root):
    """(full commit id, the main it is the merge base with), or (None, None) when there is
    no main to compare with."""
    best = None, None
    for main in MAINS:
        found = git(root, 'merge-base', main, 'HEAD')
        sha = found.stdout.strip()
        # Both are ancestors of HEAD; the later one has the other among its ancestors.
        if found.returncode == 0 and (best[0] is None or is_ancestor(root, best[0], sha)):
            if sha != best[0]:
                best = sha, main
    return best


def base_revision(root, rev=None):
    """(full commit id, note) of what to compare this branch with: `rev`, or the merge base
    when it is None. The note, or None, says whose changes besides the branch's own a
    comparison with `rev` counts. LookupError when there is no such commit."""
    base, main = with_main(root)
    if rev is None:
        if base is None:
            raise LookupError('no %s to take the merge base with: name a revision'
                              % ' or '.join(MAINS))
        return base, None
    sha = git(root, 'rev-parse', '--verify', '--quiet', rev + '^{commit}').stdout.strip()
    if not sha:
        raise LookupError('no commit %s' % rev)
    instead = '' if base is None else '; the default is the merge base with %s, %s' % (
        main, base[:12])
    if not is_ancestor(root, sha):
        count = git(root, 'rev-list', '--count', 'HEAD..' + sha).stdout.strip()
        return sha, ('%s has %s commit(s) that this branch lacks, and what they changed counts '
                     'as undone by this branch%s' % (rev, count, instead))
    if base and sha != base and is_ancestor(root, sha, base):
        return sha, ('%s is older than where this branch left main, and what main changed '
                     'since counts as this branch\'s%s' % (rev, instead))
    return sha, None
