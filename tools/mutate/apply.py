"""Writing a mutant into its file and putting the original back, byte for byte."""
import fcntl
import glob
import os
import signal
import time

from . import staged

STOPS = (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)  # what ends a run early
LOCK_TRIES = 0.2  # seconds


class Tree:
    """Where mutations apply: the checkout's `root`, and `save`, the directory keeping the
    original of each file being mutated until it is restored (build/mutate by default;
    `--at` points both at another checkout). `mutated` has, for each file this run wrote a
    mutant of, its bytes before the first and before the last one, and the last one's;
    `mutants` git's ids of all of them (staged.py)."""

    def __init__(self, root, save=None):
        self.root = root
        self.save = save or os.path.join(root, 'build', 'mutate')
        self.mutated = {}
        self.mutants = {}


def saved_path(tree, rel):
    # '%' escapes itself and '/', so every path maps back exactly.
    return os.path.join(tree.save, rel.replace('%', '%25').replace('/', '%2F') + '.orig')


def drop_bytecode(path):
    """Deletes the cached bytecode of a `.py` file (every interpreter's and level's)."""
    if path.endswith('.py'):
        stem = os.path.splitext(os.path.basename(path))[0]
        for pyc in glob.glob(os.path.join(os.path.dirname(path), '__pycache__',
                                          glob.escape(stem) + '.*.pyc')):
            os.remove(pyc)


def write_bytes(path, data):
    with open(path, 'wb') as f:
        f.write(data)
    drop_bytecode(path)


def read_bytes(path):
    try:
        with open(path, 'rb') as f:
            return f.read()
    except OSError:
        return None


def check_restored(tree):
    """Compares each file the run mutated with what it was before the first mutant, and
    prints a line for one that differs: a mutant is replaced by the original; anything else
    is another program's text and stays. True when every file is as it was, or is now."""
    whole = True
    for rel, (first, original, mutant) in sorted(tree.mutated.items()):
        path = os.path.join(tree.root, rel)
        if read_bytes(path) == mutant != original:
            write_bytes(path, original)
            print('[WARNING] %s still held a mutant after the run: restored' % rel)
        if read_bytes(path) != first:
            print('[FAIL] %s is not what it was before the run, and holds no mutant: something '
                  'else wrote it meanwhile, so verdicts may be of other code' % rel)
            whole = False
        elif os.path.exists(saved_path(tree, rel)):
            os.remove(saved_path(tree, rel))
    return whole


def lock_path(tree):
    return os.path.join(tree.save, 'lock')


def take_lock(tree):
    """Takes the tree's lock (an exclusive flock on `save`/lock, which holds the holder's
    PID): (an open file that holds it until it is closed or the process ends, None), or
    (None, the holder's PID, or '?' when it has not written it yet). The kernel drops the
    lock of a process that died, so a lock file left by one is taken over as it stands.
    Two runs in one tree once collided: one restored the other's live mutant as a leftover
    and the other crashed (12g event-log self-review)."""
    os.makedirs(tree.save, exist_ok=True)
    f = open(lock_path(tree), 'a+')
    end = time.monotonic() + LOCK_TRIES
    while True:
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            break
        except BlockingIOError:
            if time.monotonic() < end:  # held.py asks about the lock by a moment's shared one
                time.sleep(0.02)
                continue
            f.seek(0)
            holder = f.read().strip() or '?'
            f.close()
            return None, holder
    f.seek(0)
    f.truncate()
    f.write('%d\n' % os.getpid())
    f.flush()
    return f, None


def restore_all(tree):
    n, mutants = 0, {}
    if os.path.isdir(tree.save):
        for f in os.listdir(tree.save):
            if f.endswith('.orig'):
                rel = f[:-5].replace('%2F', '/').replace('%25', '%')
                with open(os.path.join(tree.save, f), 'rb') as src:
                    data = src.read()
                left = read_bytes(os.path.join(tree.root, rel))
                if left not in (None, data):
                    mutants[rel] = {staged.blob(left)}
                write_bytes(os.path.join(tree.root, rel), data)
                os.remove(os.path.join(tree.save, f))
                print('restored ' + rel)
                n += 1
    staged.Index(tree.root, known=False).report(mutants)
    return n


def entry_path(m, root):
    rel = os.path.relpath(os.path.abspath(os.path.join(root, m['file'])), root)
    return rel, os.path.join(root, rel)


def label_of(m, root, index=None):
    rel = entry_path(m, root)[0]
    # A run of several specs labels an entry `SPEC#N`, one spec's `#N`.
    prefix = '' if index is None else index + ' ' if isinstance(index, str) else '#%d ' % index
    return '%s%s: %s' % (prefix, rel,
                         m.get('why') or ('%r -> %r' % (m['from'], m['to']))[:80])


def original_of(m, root):
    """(the file's bytes, None), or (None, why) when the mutant cannot be written: the file
    is unreadable, or `from` does not occur in it exactly once."""
    try:
        with open(entry_path(m, root)[1], 'rb') as f:
            original = f.read()
        n = original.decode().count(m['from'])
    except (OSError, UnicodeDecodeError) as e:
        return None, str(e)
    if n != 1:
        return None, 'the text to replace occurs %d times (must be once)' % n
    return original, None


def mutant_of(m, root, original=None):
    """(the bytes of the mutant, None), or (None, why) as original_of; `original` is its answer
    when the caller has it."""
    why = None
    if original is None:
        original, why = original_of(m, root)
    if original is None:
        return None, why
    return original.decode().replace(m['from'], m['to']).encode(), None


def applicable(sel, root, book):
    """The (index, entry) pairs of `sel` whose mutant can be written; an [INVALID] line for
    each other, also in `book` (a verdicts.Book), and how many there were."""
    keep = []
    for i, m in sel:
        why = original_of(m, root)[1]
        if why:
            print('[INVALID] %s: %s' % (label_of(m, root, i), why))
            book.add(m, 'invalid', why)
        else:
            keep.append((i, m))
    return keep, len(sel) - len(keep)


def with_mutant(m, tree, action):
    """Runs `action(path)` with the mutant in place and restores the file after it, whatever
    happens; (result, None), or (None, why) when the mutant cannot be written."""
    rel, path = entry_path(m, tree.root)
    original, why = original_of(m, tree.root)
    if original is None:
        return None, why
    mutant = mutant_of(m, tree.root, original)[0]
    os.makedirs(tree.save, exist_ok=True)
    with open(saved_path(tree, rel), 'wb') as f:
        f.write(original)
    tree.mutated[rel] = (tree.mutated.get(rel, (original,))[0], original, mutant)
    tree.mutants.setdefault(rel, set()).add(staged.blob(mutant))
    try:
        write_bytes(path, mutant)
        return action(path), None
    finally:
        # A signal that ends the run waits until the file is whole again.
        held = signal.pthread_sigmask(signal.SIG_BLOCK, STOPS)
        try:
            found = read_bytes(path)
            if found not in (mutant, original, None):
                # Someone edited it, or an oracle did: their text is not lost with the mutant.
                other = saved_path(tree, rel)[:-len('orig')] + 'other'
                with open(other, 'wb') as f:
                    f.write(found)
                print('[WARNING] %s was changed while it held a mutant: its verdict may be of '
                      'other code; that text is now in %s'
                      % (rel, os.path.relpath(other, tree.root)))
            write_bytes(path, original)
            os.remove(saved_path(tree, rel))
        finally:
            signal.pthread_sigmask(signal.SIG_SETMASK, held)
