#!/usr/bin/env python3
"""Says whether the split of a Python file was a pure move: what it lost, added, doubled or
changed, one line each.

  tools/lint/moved_py.py OLD NEW [NEW...] [--base REV]

OLD as it was at REV (HEAD), against OLD and every NEW as they are now. OLD may be gone. Compared
is each statement at the top level of the files: a function or class by its name, an assignment by
its targets, any other (an `if`, a call) by its text. The comment right above one belongs to it.
Imports and the files' docstrings are left out, since each file has its own, and so is the order.
A function that moved and no longer finds a name is py_lint.py's to say, or a test's.

Exit: 0 when nothing but the place changed, 1 when something did, 2 when a file cannot be read."""
import argparse
import ast
import collections
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def name_of(node, text):
    """What a statement is called in the lines of this tool."""
    if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
        return node.name
    if isinstance(node, ast.Assign):
        return ', '.join(ast.unparse(t) for t in node.targets)
    if isinstance(node, (ast.AnnAssign, ast.AugAssign)):
        return ast.unparse(node.target)
    return '`%s`' % text.partition('\n')[0]


def statements(text):
    """[(name, its text with its decorators and the comment above it)] of a file's text."""
    rows, out = text.splitlines(), []
    body = ast.parse(text).body
    for i, node in enumerate(body):
        doc = i == 0 and isinstance(node, ast.Expr) and isinstance(node.value, ast.Constant)
        if doc or isinstance(node, (ast.Import, ast.ImportFrom)):
            continue
        first = min([node.lineno, *(d.lineno for d in getattr(node, 'decorator_list', ()))]) - 1
        code = '\n'.join(rows[first:node.end_lineno])
        while first and rows[first - 1].startswith('#') and not rows[first - 1].startswith('#!'):
            first -= 1
        out.append((name_of(node, code), '\n'.join(rows[first:node.end_lineno])))
    return out


def compared(before, after):
    """[a line for each statement that differs] between `before`, a list as of statements(), and
    `after`, {file: such a list}."""
    was, now = collections.defaultdict(list), collections.defaultdict(list)
    for name, text in before:
        was[name].append(text)
    for file, found in after.items():
        for name, text in found:
            now[name].append((file, text))
    out = []
    for name in [*was, *(n for n in now if n not in was)]:
        texts, places = list(was[name]), []
        for file, text in now[name]:
            if text in texts:
                texts.remove(text)
            else:
                places.append((file, text))
        for file, text in places:
            if texts:
                texts.pop(0)
                out.append('changed: %s, in %s' % (name, file))
            elif any(text == old for old in was[name]):
                out.append('twice:   %s, in %s' % (name, ' and '.join(f for f, _ in now[name])))
            else:
                out.append('new:     %s, in %s' % (name, file))
        out += ['lost:    ' + name for _ in texts]
    return out


def main(argv=None, root=ROOT):
    ap = argparse.ArgumentParser(description=__doc__, allow_abbrev=False,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('old', metavar='OLD')
    ap.add_argument('new', metavar='NEW', nargs='+')
    ap.add_argument('--base', metavar='REV', default='HEAD')
    a = ap.parse_args(argv)
    old, *new = (os.path.relpath(os.path.join(root, f), root) for f in (a.old, *a.new))
    shown = subprocess.run(['git', 'show', '%s:%s' % (a.base, old)], cwd=root, text=True,
                           capture_output=True)
    if shown.returncode:
        print('[FAIL] moved_py: %s' % shown.stderr.strip())
        return 2
    after = {}
    try:
        before = statements(shown.stdout)
        for file in dict.fromkeys([old, *new]):
            path = os.path.join(root, file)
            if file != old or os.path.exists(path):
                with open(path, encoding='utf-8') as f:
                    after[file] = statements(f.read())
    except (OSError, SyntaxError) as why:
        print('[FAIL] moved_py: %s' % why)
        return 2
    differs = compared(before, after)
    for line in differs:
        print('    ' + line)
    print('[%s] moved_py %s: %d statements at %s, %d now: %s' % (
        'FAIL' if differs else 'ok', old, len(before), a.base, sum(map(len, after.values())),
        '%d differ' % len(differs) if differs else 'nothing but their place changed'))
    return 1 if differs else 0


if __name__ == '__main__':
    sys.exit(main())
