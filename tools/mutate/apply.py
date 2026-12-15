"""Writing a mutant into its file and putting the original back, byte for byte."""
import glob
import os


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


def applicable(sel, root):
    """The (index, entry) pairs of `sel` whose mutant can be written; an [INVALID] line for
    each other, and how many there were."""
    keep = []
    for i, m in sel:
        why = original_of(m, root)[1]
        if why:
            print('[INVALID] %s: %s' % (label_of(m, root, i), why))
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
        write_bytes(path, original)
        os.remove(saved_path(tree, rel))
