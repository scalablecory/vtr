#!/usr/bin/env python3
"""Removes test cases that are to go, whole, with the mutation entries that only they kill.

  tools/lint/remove_cases.py FILE "CASE NAME" ["CASE NAME"...] [FILE "CASE NAME"...] [--dry-run]

Each name is the exact name of one TEST_CASE in the FILE before it, as `tools/check.py list` prints
it. The case goes with the comment that stands directly above it. So does each entry of a tracked
*mutations.json whose `filter` names no other case of its `test`; one that other cases kill too is
named and stays, as is a `cmd` that holds a removed name. What only a removed case used (a helper, a
fixture, an include) stays: the compiler names some of it.

Exit 2, with nothing written, when a name is not there or is there twice, or when a FILE or a
spec that would change has changes that are not committed.
"""
import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import cxx  # noqa: E402  puts tools/size on the path
import size_check  # noqa: E402
sys.path.insert(0, os.path.dirname(HERE))
import cmake_tests  # noqa: E402
from mutate import spec as specs_of  # noqa: E402


def case_spans(text):
    """[(name, start, end)] of each TEST_CASE of `text`: from the comment directly above it to
    the end of its last line, with one empty line behind it."""
    code = size_check.blank(text)[0]
    pairs = cxx.brace_pairs(code)
    starts = [0]
    for line in text.splitlines(keepends=True):
        starts.append(starts[-1] + len(line))
    out = []
    for number, name in cmake_tests.case_names(text):
        at = text.index('TEST_CASE', starts[number - 1])
        if not code.startswith('TEST_CASE', at):  # in a comment or a string
            continue
        first = text.count('\n', 0, at)  # (case_names may count an empty line above it)
        while first > 0 and text[starts[first - 1]:starts[first]].lstrip().startswith('//'):
            first -= 1
        end = text.find('\n', pairs[code.index('{', at)]) + 1 or len(text)
        if text.startswith('\n', end):
            end += 1
        out.append((name, starts[first], end))
    return out


def without_cases(text, names):
    """(`text` without the cases `names`, the names that it has left). Raises ValueError for a
    name that is not the name of exactly one case."""
    spans = case_spans(text)
    for name in names:
        found = sum(n == name for n, _, _ in spans)
        if found != 1:
            raise ValueError('%s case is named %r' % ('no' if not found else found, name))
    for name, start, end in reversed(spans):
        if name in names:
            text = text[:start] + text[end:]
    return text.rstrip('\n') + '\n', [n for n, _, _ in spans if n not in names]


def judge(entry, going, left_in, tests):
    """'goes', 'stays' (other cases kill it too), or None when no case of `going` ({path: names})
    is its oracle. `left_in(source)` gives the names of the cases that a source has afterwards."""
    if entry.get('cmd'):
        return 'stays' if any(n in entry['cmd'] for ns in going.values() for n in ns) else None
    flt = entry.get('filter')
    paths = [p for p, names in going.items() if flt and any(flt in n for n in names)]
    if not paths:
        return None
    sources = (tests(entry.get('preset') or 'linux-gcc') or {}).get(entry.get('test')) or ()
    if not any(s.endswith('/' + p) for s in sources for p in paths):  # (they are absolute)
        return None
    return 'stays' if any(flt in n for s in sources for n in left_in(s)) else 'goes'


def dirty(root, paths):
    return subprocess.run(['git', 'status', '--porcelain', '--', *paths], cwd=root, check=True,
                          capture_output=True, text=True).stdout.splitlines()


def read(root, path):
    with open(os.path.join(root, path), encoding='utf-8') as f:
        return f.read()


def main(argv=None, root=ROOT, tests=None):
    """`root` and `tests` (a CtestTables) are for the tests."""
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('file')
    ap.add_argument('names', nargs='+', metavar='NAME', help='a case of the file before it, or '
                    'another file')
    ap.add_argument('--dry-run', action='store_true', help='print, write nothing')
    args = ap.parse_args(argv)
    going, new, left = {}, {}, {}
    for word in [args.file, *args.names]:
        if not going or word.endswith(('.cpp', '.hpp')):
            path = os.path.relpath(os.path.abspath(os.path.join(root, word)), root)
            going[path] = []
        else:
            going[path].append(word)
    for path, names in going.items():
        try:
            new[path], left[path] = without_cases(read(root, path), names)
        except (OSError, ValueError) as e:
            print('remove_cases: %s: %s; nothing was written' % (path, e))
            return 2
    tests = tests or specs_of.ctest_tables(root)

    def left_in(source):
        for path, names in left.items():
            if source.endswith('/' + path):
                return names
        return [n for _, n in cmake_tests.case_names(specs_of.text_or_none(root, source) or '')]

    lines = ['%s: removed "%s"' % (path, n) for path, names in going.items() for n in names]
    for spec in specs_of.tracked_specs(root):
        old = read(root, spec)
        gone = []
        for i, entry in enumerate(json.loads(old)):
            verdict = judge(entry, going, left_in, tests)
            if verdict == 'goes':
                gone.append(entry)
            if verdict:
                lines.append('%s#%d %s: %s' % (spec, i, verdict, entry.get('why', '?')))
        if gone:
            new[spec] = specs_of.without(old, gone)
    changed = dirty(root, new)
    if changed:
        print('remove_cases: commit these first, nothing was written:', *changed, sep='\n  ')
        return 2
    print('\n'.join(lines))
    for name, what in new.items():
        if not args.dry_run:
            with open(os.path.join(root, name), 'w', encoding='utf-8') as f:
                f.write(what)
    print('remove_cases: %s %s' % ('would change' if args.dry_run else 'changed', ', '.join(new)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
