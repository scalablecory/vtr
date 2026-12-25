"""Whether git was given a mutant: `git add` or `git commit` in the checkout while a run had one
in its file takes it, and the file itself is whole again a moment later, so `git status` shows
nothing out of place but a change nobody made. tools/commit_checks.py refuses during a run;
what was staged or committed without it is found here, when the run ends."""
import hashlib
import os
import subprocess


def blob(data):
    """git's id of a file with the content `data`."""
    return hashlib.sha1(b'blob %d\0' % len(data) + data).hexdigest()


def git(root, *args):
    """What git prints, '' when it fails."""
    p = subprocess.run(['git', *args], cwd=root, capture_output=True, text=True,
                       errors='surrogateescape')
    return p.stdout if p.returncode == 0 else ''


class Index:
    """What git had of the checkout at `root` when a run began, which is not known (`known`
    is False) of a run that was killed: then what is staged counts, whenever it was."""

    def __init__(self, root, known=True):
        self.root = root
        self.before = self.blobs() if known else set()
        self.head = git(root, 'rev-parse', '-q', '--verify', 'HEAD').strip() if known else ''

    def blobs(self, *paths):
        """{(path, blob id)} of the index, of `paths` alone when any is given."""
        out = set()
        for line in git(self.root, 'ls-files', '-s', '-z', '--', *paths).split('\0'):
            meta, tab, path = line.partition('\t')
            if tab:
                out.add((path, meta.split()[1]))
        return out

    def commits(self, paths):
        """[(commit, path, blob id)] of what was committed to `paths` since the run began."""
        out, commit = [], None
        if not self.head:
            return out
        text = git(self.root, '-c', 'core.quotePath=false', 'log', '--format=commit %H', '--raw',
                   '--no-abbrev', '--no-renames', self.head + '..HEAD', '--', *paths)
        for line in text.splitlines():
            if line.startswith('commit '):
                commit = line.split()[1]
            elif line.startswith(':'):
                meta, _, path = line.partition('\t')
                out.append((commit, path, meta.split()[3]))
        return out

    def report(self, mutants):
        """Prints a line for each file whose mutant git was given since the run began, and
        returns whether there was none. `mutants`: {path: the blob ids of its mutants}."""
        # A file outside the repository (`--cmd` takes any) is none that git could take.
        paths = sorted(p for p in mutants if p.split(os.sep)[0] != os.pardir)
        if not paths:
            return True
        lines = ['the index holds a mutant of %s, staged while this run had it in the file: '
                 '`git add %s` stages the file as it is now' % (path, path)
                 for path, id_ in sorted(self.blobs(*paths) - self.before)
                 if id_ in mutants[path]]
        lines += ['the commit %s holds a mutant of %s, committed while this run had it in the '
                  'file: commit the file as it is now, before anyone takes that commit'
                  % (commit[:12], path) for commit, path, id_ in self.commits(paths)
                  if id_ in mutants.get(path, ())]
        for line in lines:
            print('[FAIL] ' + line)
        return not lines
