#!/usr/bin/env python3
"""The Python checks of `tools/check.py lint`: a changed `.py` file must compile, import
nothing it does not use, have no operator, comma or comment that lost a space beside it (`x =1`),
and keep the lines a change adds within 100 characters and free of a search that follows links
(`glob` with `recursive=True`, `os.walk` with `followlinks=True`).

  py_lint.py FILE ...                 check these files, every line's length
  py_lint.py --changed [REV]          the .py files changed since REV's merge base (main)
                                      and in the working tree; lengths and searches of added
                                      lines only

There is no third-party Python linter on the machine, and nothing checked Python files
before (tools batch 4 self-review: line lengths checked with awk). An import is unused
when its name appears nowhere else in the module, as a name or in a string (an
`__all__`); a line holding `noqa`, `from __future__` and `__init__.py` files are left
out. The length rule holds for added lines only, since 347 lines of the tree were longer
when it came; a file given by name is checked whole. A long line in a docstring or `#`
comment paragraph that `tools/lint/rewrap.py` can shorten is reported with the command
that refills it. A file under `tools/` that starts with `#!` must be executable, since the
documents run the tools by path.
"""
import ast
import importlib.util
import io
import os
import re
import subprocess
import sys
import tokenize

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LIMIT = 100
_spec = importlib.util.spec_from_file_location(
    'rewrap', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rewrap.py'))
rewrap = importlib.util.module_from_spec(_spec)  # names the command that refills a line
_spec.loader.exec_module(rewrap)
# The operators that always stand between two values: `-` and `*` need not.
BETWEEN = frozenset('= += -= *= /= //= %= |= &= ^= <<= >>= **= @= == != < > <= >= -> := % // / | & '
                    '^ << >>'.split())
CLOSES = tuple(',)]}:!')  # no value
ENDS = (tokenize.NL, tokenize.NEWLINE, tokenize.COMMENT)
LAYOUT = (tokenize.NL, tokenize.NEWLINE, tokenize.INDENT, tokenize.DEDENT)
TIGHT = 20  # a file with more than one comma in so many without a space is written that way
HUNK = re.compile(r'^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@')


def problems(path, text, added=None):
    """[(line, message)] for the Python source `text` (the file `path`'s). `added`: the
    line numbers whose length is checked (None: every line)."""
    try:
        tree = ast.parse(text, path)
    except SyntaxError as e:
        return [(e.lineno or 0, 'does not compile: %s' % e.msg)]
    out = []
    lines = text.splitlines()
    refill = None
    for i, line in enumerate(lines, 1):
        if len(line) > LIMIT and (added is None or i in added):
            if refill is None:
                refill = rewrap.refillable(path, text, LIMIT)
            why = 'line of %d characters (at most %d)' % (len(line), LIMIT)
            if i in refill:
                why += '; refill it: tools/lint/rewrap.py %s %d' % (path, i)
            out.append((i, why))
    out += lost_spaces(text)
    out += [(line, why) for line, why in followed_links(tree) if added is None or line in added]
    if not os.path.basename(path) == '__init__.py':
        out += unused_imports(tree, lines)
    return sorted(out)


def lost_spaces(text):
    """[(line, message)]: an operator between two values with a space on one side only, a comment
    behind code with a single one, and, in a file that puts a space after its commas, a comma
    without. An edit whose text ends in a space may lose it, which no compiler minds."""
    out, tight, wide = [], [], 0
    tokens = list(tokenize.generate_tokens(io.StringIO(text).readline))
    for before, one, after in zip(tokens, tokens[1:], tokens[2:]):
        left = before.end[0] == one.start[0] and one.start[1] - before.end[1]
        right = one.end[0] == after.start[0] and after.type not in ENDS and \
            after.start[1] - one.end[1]
        if one.type == tokenize.COMMENT and left == 1 and before.type not in LAYOUT:
            out.append((one.start[0], 'one space before the comment, not two'))
        elif one.type == tokenize.OP and one.string == ',' and right is not False and \
                after.string not in CLOSES:
            if right:
                wide += 1
            else:
                tight.append((one.start[0], 'no space after a comma'))
        # `, /` ends the parameters that have no name, and `{x = }` in an f-string prints both.
        elif one.type == tokenize.OP and one.string in BETWEEN and left is not False and \
                right is not False and bool(left) != bool(right) and after.string not in CLOSES:
            out.append((one.start[0], 'a space on one side only of `%s`' % one.string))
    return out + (tight if TIGHT * len(tight) < wide else [])


def followed_links(tree):
    """The searches of a directory that go through a link: one to a directory above it is
    searched some forty times over, each inside the other."""
    return [(k.value.lineno, '%s=True follows links, also one to a directory above: use '
             "pathlib's rglob, or os.walk without followlinks" % k.arg)
            for node in ast.walk(tree) if isinstance(node, ast.Call) for k in node.keywords
            if k.arg in ('recursive', 'followlinks', 'recurse_symlinks')
            and isinstance(k.value, ast.Constant) and k.value.value is True]


def unused_imports(tree, lines):
    imported = []
    for node in ast.walk(tree):
        if not isinstance(node, (ast.Import, ast.ImportFrom)):
            continue
        if isinstance(node, ast.ImportFrom) and node.module == '__future__':
            continue
        if 'noqa' in lines[node.lineno - 1]:
            continue
        for alias in node.names:
            name = (alias.asname or alias.name).split('.')[0]
            if name != '*':
                imported.append((node.lineno, name))
    used = {n.id for n in ast.walk(tree) if isinstance(n, ast.Name)}
    words = {w for n in ast.walk(tree) if isinstance(n, ast.Constant)
             and isinstance(n.value, str) for w in re.findall(r'\w+', n.value)}
    return [(line, 'imports %s, which it does not use' % name) for line, name in imported
            if name not in used and name not in words]


def git(args, root):
    p = subprocess.run(['git'] + args, cwd=root, capture_output=True, text=True)
    return p.stdout if p.returncode == 0 else ''


def added_lines(path, base, root=ROOT):
    """The line numbers of `path` added or changed since `base` (a commit; the working tree
    counts), or None for a file git does not track (every line is new)."""
    if not git(['ls-files', path], root).strip():
        return None
    out = set()
    for line in git(['diff', '-U0', base, '--', path], root).splitlines():
        m = HUNK.match(line)
        if m:
            start, count = int(m.group(1)), int(m.group(2) or 1)
            out |= set(range(start, start + count))
    return out


def changed_python(rev, root=ROOT):
    """(the base commit, the .py files changed since the merge base of `rev` and HEAD or
    untracked, that exist)."""
    base = (git(['merge-base', rev, 'HEAD'], root).strip() or rev) if rev else 'HEAD'
    files = set(git(['diff', '--name-only', base, '--'], root).split())
    files |= set(git(['ls-files', '--others', '--exclude-standard'], root).split())
    return base, sorted(f for f in files if f.endswith('.py')
                        and os.path.isfile(os.path.join(root, f)))


def check(files, base=None, root=ROOT):
    """[(path, line, message)] for `files` (relative to `root`); with `base`, line lengths
    only on the lines added since it."""
    out = []
    for f in files:
        with open(os.path.join(root, f), encoding='utf-8', errors='replace') as fh:
            text = fh.read()
        added = added_lines(f, base, root) if base else None
        if (f.startswith('tools/') and text.startswith('#!')
                and not os.access(os.path.join(root, f), os.X_OK)):
            out.append((f, 1, 'has a #! line and is not executable: chmod +x %s' % f))
        out += [(f, line, why) for line, why in problems(f, text, added)]
    return out


def main(argv=None, root=ROOT):
    argv = sys.argv[1:] if argv is None else argv
    if argv[:1] == ['--changed'] and len(argv) < 3:
        rev = argv[1] if len(argv) > 1 else 'main'
        if not git(['rev-parse', '--verify', '--quiet', rev + '^{commit}'], root).strip():
            print('py_lint: %s is no commit here, so nothing was checked' % rev)
            return 2
        base, files = changed_python(rev, root)
        found = check(files, base, root)
    elif argv and not any(a.startswith('-') for a in argv):
        files = argv
        gone = [f for f in files if not os.path.isfile(f)]
        if gone:
            print('py_lint: no such file, so nothing was checked: %s' % ', '.join(gone))
            return 2
        found = check([os.path.relpath(os.path.abspath(f), root) for f in files], None, root)
    else:
        print(__doc__)
        return 2
    for f, line, why in found:
        print('%s:%d: %s' % (f, line, why))
    print('py_lint: %d file(s), %d problem(s)' % (len(files), len(found)))
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
