"""The state of a checkout's files, cheaply: its commit, and git's blob id of each path that
differs from it (staged, unstaged or untracked and not ignored; a deleted one has none).
With the commit's own tree that tells the blob of every file at the moment of a run, so a
fingerprint can be computed later, from any worktree of the repository (fingerprint.py).

Taking one runs three git commands side by side (about 40 ms on a 35,000-file tree) and
hashes the files that differ."""
import hashlib
import json
import os
import subprocess


class Snapshot:
    def __init__(self, commit, dirty):
        self.commit, self.dirty = commit, dirty  # {path: blob id or None}

    def key(self):
        return hashlib.sha256(json.dumps([self.commit, sorted(self.dirty.items())])
                              .encode()).hexdigest()[:32]

    def dirty_json(self):
        return json.dumps(self.dirty, sort_keys=True)

    @classmethod
    def of_row(cls, commit, dirty_json):
        return cls(commit, json.loads(dirty_json))


def blob_of_file(path):
    """git's blob id of the file at `path` (a link: of its target's name), None if none."""
    try:
        if os.path.islink(path):
            data = os.fsencode(os.readlink(path))
        else:
            with open(path, 'rb') as f:
                data = f.read()
    except OSError:
        return None
    return hashlib.sha1(b'blob %d\0' % len(data) + data).hexdigest()


def take(root):
    """The Snapshot of the checkout at `root`; None when git cannot tell it."""
    cmds = [['git', 'rev-parse', 'HEAD'],
            ['git', 'diff-index', '--name-only', '-z', '--no-renames', 'HEAD'],
            ['git', 'ls-files', '--others', '--exclude-standard', '-z']]
    try:
        procs = [subprocess.Popen(c, cwd=root, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL) for c in cmds]
    except OSError:
        return None
    outs = [p.communicate()[0] for p in procs]
    if any(p.returncode for p in procs):
        return None
    commit = outs[0].decode().strip()
    paths = {p for out in outs[1:] for p in out.decode('utf-8', 'surrogateescape').split('\0')
             if p}
    return Snapshot(commit, {p: blob_of_file(os.path.join(root, p)) for p in sorted(paths)})


class Blobs:
    """The blob of each path at a snapshot: the commit's tree (read once per commit) under
    the snapshot's changes. `root` is any checkout of the repository."""

    def __init__(self, root):
        self.root, self.trees = root, {}

    def tree(self, commit):
        """{path: blob id} of the commit; None when git does not have it."""
        if commit not in self.trees:
            p = subprocess.run(['git', 'ls-tree', '-r', '-z', '--full-tree', commit],
                               cwd=self.root, capture_output=True)
            tree = None
            if p.returncode == 0:
                tree = {}
                for line in p.stdout.decode('utf-8', 'surrogateescape').split('\0'):
                    if '\t' in line:
                        meta, path = line.split('\t', 1)
                        parts = meta.split()
                        if parts[1] == 'blob':
                            tree[path] = parts[2]
            self.trees[commit] = tree
        return self.trees[commit]

    def at(self, snap):
        """{path: blob id} of every file at the snapshot `snap`; None when its commit is
        gone."""
        tree = self.tree(snap.commit) if snap.commit else {}
        if tree is None:
            return None
        if not snap.dirty:
            return tree
        out = dict(tree)
        for path, blob in snap.dirty.items():
            if blob is None:
                out.pop(path, None)
            else:
                out[path] = blob
        return out
