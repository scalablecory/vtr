"""Writing a mutant into its file and putting the original back, byte for byte."""
import fcntl
import glob
import os
import signal

STOPS = (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)  # what ends a run early


class Tree:
    """Where mutations apply: the checkout's `root`, and `save`, the directory keeping the
    original of each file being mutated until it is restored (build/mutate by default;
    `--at` points both at another checkout)."""

    def __init__(self, root, save=None):
        self.root = root
        self.save = save or os.path.join(root, 'build', 'mutate')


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
    try:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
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
    n = 0
    if os.path.isdir(tree.save):
        for f in os.listdir(tree.save):
            if f.endswith('.orig'):
                rel = f[:-5].replace('%2F', '/').replace('%25', '%')
                with open(os.path.join(tree.save, f), 'rb') as src:
                    data = src.read()
                write_bytes(os.path.join(tree.root, rel), data)
                os.remove(os.path.join(tree.save, f))
                print('restored ' + rel)
                n += 1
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
    text = original.decode()
    os.makedirs(tree.save, exist_ok=True)
    with open(saved_path(tree, rel), 'wb') as f:
        f.write(original)
    try:
        write_bytes(path, text.replace(m['from'], m['to']).encode())
        return action(path), None
    finally:
        # A signal that ends the run waits until the file is whole again.
        held = signal.pthread_sigmask(signal.SIG_BLOCK, STOPS)
        try:
            write_bytes(path, original)
            os.remove(saved_path(tree, rel))
        finally:
            signal.pthread_sigmask(signal.SIG_SETMASK, held)
