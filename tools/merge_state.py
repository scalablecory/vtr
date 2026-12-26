"""What the steps of tools/merge.py share: git in a checkout, the content of its files as one
word, and what `check` and `tests` found for which content (build/merge/state.json)."""
import fcntl
import json
import os
import subprocess

import commit_checks
import gate_reach  # which files are code
from mutate import proven  # the content of the tree's files

MAIN = 'origin/main'
REFUSED = 2
GOOD = ('passed', 'known skips', 'gated')  # the results of a word that hold up no push
KEPT = 20  # how many states of the files `check` and `tests` are remembered for


def git(root, *args):
    return subprocess.run(['git', *args], cwd=root, capture_output=True, text=True,
                          errors='replace')


def out(root, *args):
    """What git prints; RuntimeError with its message when it fails."""
    p = git(root, *args)
    if p.returncode:
        raise RuntimeError('git %s: %s' % (' '.join(args[:3]), (p.stderr or p.stdout).strip()))
    return p.stdout


def to_the_end(root, *args):
    """A git command that writes, out of reach of the terminal's Ctrl-C: it ends by itself,
    and what git leaves is whole."""
    p = subprocess.Popen(['git', *args], cwd=root, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, errors='replace',
                         start_new_session=True)
    try:
        text = p.communicate()[0]
    except KeyboardInterrupt:
        p.communicate()
        raise
    return p.returncode, text


def commit_of(root, rev):
    return git(root, 'rev-parse', '--verify', '-q', rev + '^{commit}').stdout.strip()


def names(text):
    return [f for f in text.split('\0') if f]


def status(root, *args):
    """[(git's two letters, file)] of `git status`."""
    return [(e[:2], e[3:]) for e in names(out(root, 'status', '--porcelain', '--no-renames',
                                              '-z', *args))]


def say(lines, most=20):
    for line in lines[:most]:
        print('    ' + line)
    if len(lines) > most:
        print('    ... and %d more' % (len(lines) - most))


def base_of(root):
    """Where this checkout left origin/main."""
    return out(root, 'merge-base', MAIN, 'HEAD').strip()


def changed(root, base):
    """The files that differ from `base`, committed or not."""
    files = commit_checks.changed(root, base)
    if files is None:
        raise RuntimeError('git cannot tell what differs from %s' % base)
    return sorted(files)


# -- what is known of these files, in build/merge/state.json: `checked`, {content: whether `check`
# passed}, and `tested`, {content of the code: {"PRESET WORD": result}}, the newest last

def state_path(root):
    return os.path.join(root, 'build', 'merge', 'state.json')


def load(root):
    try:
        with open(state_path(root), encoding='utf-8') as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def save(root, part, files, value, add=False):
    """Remembers `value` for the content `files` in `part` of the state; None forgets it. With
    `add` a dictionary's entries join those known. Runs side by side take turns (`tests` of one
    preset each)."""
    os.makedirs(os.path.dirname(state_path(root)), exist_ok=True)
    with open(state_path(root) + '.lock', 'w', encoding='utf-8') as turn:
        fcntl.flock(turn, fcntl.LOCK_EX)
        state = load(root)
        known = dict(state.get(part, {}))
        before = known.pop(files, None)
        if value is not None:
            known[files] = {**(before or {}), **value} if add else value
        state[part] = dict(list(known.items())[-KEPT:])
        with open(state_path(root) + '.tmp', 'w', encoding='utf-8') as f:
            json.dump(state, f, indent=1)
        os.replace(state_path(root) + '.tmp', state_path(root))


def code_of(files):
    """Those that a test may be built from: no document and no mutation spec."""
    return [f for f in gate_reach.code(files) if not f.endswith('.md')]


def content(root, code=False, commit=None):
    """The files of the working tree, or of `commit`, as one word; with `code` only code_of's."""
    if commit:
        ids = {path: meta.split()[2] for meta, path in (
            e.split('\t', 1) for e in names(out(root, 'ls-tree', '-r', '-z', commit)))}
    else:
        ids = proven.Files(root).ids
    return proven.digest([(p, ids[p]) for p in (code_of(ids) if code else sorted(ids))])
