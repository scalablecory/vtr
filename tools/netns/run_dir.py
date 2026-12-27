"""A temporary directory that goes with the test that made it: `run_dir.make('hello-linux')`.

It is deleted when the process ends. A process that is killed leaves it, so each new one first
deletes those of this checkout whose process has gone: the maker holds a lock on the file OWNER
in it, which also names the checkout. Another checkout's are never touched.

A test's fixtures often read a log there after they stopped what wrote it, so nothing has to
delete it earlier. To look at one afterwards, copy it before the next test starts."""
import atexit
import fcntl
import glob
import os
import shutil
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OWNER = '.vtr-owner'
held = []  # the locks' files, open until the process ends
kept = set()


def make(name, root=ROOT, base=None):
    """A new directory `vtr-NAME-*` in `base`, the system's temporary directory by default."""
    base = base or tempfile.gettempdir()
    sweep(root, base)
    path = tempfile.mkdtemp(prefix='vtr-%s-' % name, dir=base)
    # Locked before it has the name that a sweep looks for.
    new = os.path.join(path, OWNER + '.new')
    f = open(new, 'w')
    fcntl.flock(f, fcntl.LOCK_EX)
    f.write(root)
    f.flush()
    os.rename(new, os.path.join(path, OWNER))
    held.append(f)
    atexit.register(remove, path, os.getpid())
    return path


def keep(path):
    """`path`, which make() gave, stays when this process ends, until the next make()."""
    kept.add(path)


def remove(path, pid):
    if os.getpid() == pid and path not in kept:  # not a forked child that ends as Python does
        shutil.rmtree(path, ignore_errors=True)


def sweep(root, base):
    """Deletes the directories of `root`'s processes that have gone."""
    for owner in glob.glob(os.path.join(glob.escape(base), 'vtr-*', OWNER)):
        try:
            with open(owner) as f:
                if f.read() != root:
                    continue
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                shutil.rmtree(os.path.dirname(owner), ignore_errors=True)
        except OSError:  # held by a process that runs, or gone meanwhile
            continue
