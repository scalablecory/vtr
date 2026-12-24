"""`tools/decisions.py renumber` and `reserve`: moving a decision record to another number, and
taking a number that no other branch has."""
import bisect
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import merge_base  # noqa: E402

DIR = 'design/decisions/'
RECORD = re.compile(r'(?:^|/)design/decisions/(\d{4})-[^/]*\.md$')
RESERVED = 'refs/decisions/'


def git(root, *args):
    return subprocess.run(['git', *args], cwd=root, capture_output=True, text=True,
                          errors='replace')


# ---- the numbers taken -----------------------------------------------------------------

def taken(root):
    """The numbers that a record has: in the checkout, or on any branch of this repository or
    of its remotes as last fetched."""
    names = [DIR + f for f in os.listdir(os.path.join(root, DIR))]
    for ref in git(root, 'for-each-ref', '--format=%(refname)', 'refs/heads',
                   'refs/remotes').stdout.split():
        names += git(root, 'ls-tree', '--name-only', ref, DIR).stdout.splitlines()
    return {m.group(1) for m in map(RECORD.search, names) if m}


def reserve(root, count):
    """Takes the next `count` numbers after the highest record's that no session has taken,
    each as a ref, which every worktree of the repository sees; the numbers."""
    out, n = [], max(map(int, taken(root)), default=0)
    while len(out) < count:
        n += 1
        ref = '%s%04d' % (RESERVED, n)
        # The zeros: only if no other session has made the ref since.
        p = git(root, 'update-ref', ref, 'HEAD', '0' * 40)
        if p.returncode == 0:
            out.append('%04d' % n)
        elif git(root, 'rev-parse', '-q', '--verify', ref).returncode != 0:
            raise ValueError('git cannot write %s: %s' % (ref, p.stderr.strip()))
    return out


# ---- renumbering -----------------------------------------------------------------------

def record_of(records, name):
    """The one of `records` (paths) that `name` means: a number, a path or a file name.
    ValueError when there is none, or two of that number."""
    found = [r for r in records if name in (r, os.path.basename(r)) or
             re.fullmatch(r'\d{4}', name) and os.path.basename(r).startswith(name + '-')]
    if len(found) == 1:
        return found[0]
    raise ValueError('no record %s' % name if not found else
                     'two records have that number, so name the file: %s' % ', '.join(found))


def added_lines(root, base):
    """{file: the numbers of its lines that the commit `base` lacks}, committed or not."""
    out, path = {}, None
    for line in git(root, 'diff', '-U0', '--no-renames', '--no-ext-diff', '--no-color',
                    '--src-prefix=a/', '--dst-prefix=b/', base, '--').stdout.split('\n'):
        if line.startswith('+++ '):
            path = line[6:] if line.startswith('+++ b/') else None
        m = re.match(r'@@ -\S+ \+(\d+)(?:,(\d+))? @@', line)
        if m and path:
            first = int(m.group(1))
            out.setdefault(path, set()).update(range(first, first + int(m.group(2) or 1)))
    return out


def renumber_text(text, stem, new, cite, lines=None):
    """(`text` with the citations of the record `stem` (its file name without .md) moved to
    the number `new`, how many, the lines that hold the bare old number still). Its name is
    always its own; another citation (a match of `cite`, decisions.CITE) counts when it is
    on one of `lines`, or anywhere without them."""
    old = stem[:4]
    ends = [m.start() for m in re.finditer('\n', text)]

    def line_of(pos):
        return bisect.bisect_left(ends, pos) + 1

    def ours(pos):
        return lines is None or line_of(pos) in lines
    number = re.compile(r'(?<![\w-])%s(?![\w-])' % old)
    # `[0055](../design/decisions/0055-slug.md)`: the link says whose the number is.
    link = re.compile(r'\[(%s)\]\([^()\s]*?((?<!\d)%s-[\w-]*)' % (old, old))
    linked = {m.start(1): m.group(2) == stem for m in link.finditer(text)}
    spots = {m.start() for m in re.finditer(r'(?<!\d)%s(?![\w-])' % re.escape(stem), text)}
    spots.update(p for p, mine in linked.items() if mine)
    for m in cite.finditer(text):
        spots.update(p for p in (m.start() + n.start() for n in number.finditer(m.group()))
                     if p not in linked and ours(p))
    # `decision` at the end of a comment's line, the number on the next one.
    spots.update(m.start(1) for m in re.finditer(
        r'\b[Dd]ecisions?\n[ \t]*(?://+|#+|\*)[ \t]*(%s)(?![\w-])' % old, text) if ours(m.start(1)))
    for p in sorted(spots, reverse=True):
        text = text[:p] + new + text[p + len(old):]
    return text, len(spots), sorted({line_of(m.start()) for m in number.finditer(text)
                                     if m.start() not in linked and ours(m.start())})


def plan(root, name, new, files, cite, base=None):
    """What `renumber` would do: (the record's path, its new path, {file: (new text, number
    of citations)}, [(file, line, text)] of the bare numbers left, a note). `files` are the
    tracked files to look in. When `base` (by default where the branch left main) has another
    record of the old number, only the lines that it lacks are this record's."""
    path = record_of([f for f in files if RECORD.search(f)], name)
    if not re.fullmatch(r'\d{4}', new):
        raise ValueError('%s is no record number (four digits)' % new)
    if any(os.path.basename(f).startswith(new + '-') for f in files if RECORD.search(f)):
        raise ValueError('%s is taken' % new)
    stem = os.path.basename(path)[:-len('.md')]
    base = base or merge_base.with_main(root)[0]
    theirs = [f for f in git(root, 'ls-tree', '--name-only', base, DIR).stdout.splitlines()
              if os.path.basename(f).startswith(stem[:5]) and f != path] if base else []
    lines, note = None, 'every citation of %s' % stem[:4]
    if theirs:
        lines = added_lines(root, base)
        note = 'only citations on lines that %s lacks: it has %s' % (base[:12], theirs[0])
    texts, left = {}, []
    for f in files:
        try:
            with open(os.path.join(root, f), encoding='utf-8') as fh:
                text = fh.read()
        except (OSError, UnicodeDecodeError):
            continue
        if stem[:4] not in text:
            continue
        got, count, bare = renumber_text(text, stem, new, cite,
                                         None if lines is None else lines.get(f, set()))
        if f == path:
            got, title = re.subn(r'\A# %s\b' % stem[:4], '# ' + new, got)
            count += title
            bare = [n for n in bare if n != 1 or not title]
        if count:
            texts[f] = got, count
        shown = got.split('\n')
        left += [(f, n, shown[n - 1].strip()) for n in bare]
    return path, DIR + new + stem[4:] + '.md', texts, left, note


def apply(root, path, new_path, texts):
    for f, (text, _) in texts.items():
        with open(os.path.join(root, f), 'w', encoding='utf-8') as fh:
            fh.write(text)
    p = git(root, 'mv', path, new_path)
    if p.returncode != 0:
        raise ValueError('git mv %s: %s' % (path, p.stderr.strip()))
