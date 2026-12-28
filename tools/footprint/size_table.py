#!/usr/bin/env python3
"""The table of a README that says what each call adds to a program, measured again.

    size_table.py COMPONENT [--write | --built PROGRAM...]
    size_table.py COMPONENT --alike [--built PROGRAM...]

COMPONENT's tests/sizes.json names the programs, those of a vtr_size_programs() in its
CMakeLists.txt, and the rows:

    {"programs": "drive_size", "rows": [
      {"part": 1, "over": 0, "text": "calls `append()`"},
      {"part": 3, "over": 1, "text": "and calls `list()`"}]}

A row is what the program <programs>_<part> has more than <programs>_<over>: bytes of code
(.text) and of constants (.rodata). Over the first row's `over`, the program that every other is
compared with, it is a plain number; over another it has its sign. The programs are built on
linux-clang, through check.py.

The test <programs>_table of vtr_size_programs() gives the built programs with --built. It lets a
number of the README be old by 2 % or 256 bytes, whichever is more, so that not every change to a
library below has to touch the table; a row that is further off, or that is not there, fails.

It prints the rows, and compares each with the README's row of the same text. Exit status: 0 the
README has them all as they are; 1 the table is old, or lacks a row (what the README says is
printed; --write puts the measured rows in, and passes when each had its place); 2 nothing was
measured.

--alike names instead each two rows over one program whose code differs by less than 1 %: calls
that do different things and cost the same, since one links the other's steps, or both link the
same ones. It is a question to the library, not a fault: exit status 0.

Tests: tools/tests/test_size_table.py; mutations: tools/tests/size_table_mutations.json."""
import argparse
import itertools
import json
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_at  # noqa: E402  where a built target's file is
import check  # noqa: E402  the component's directory
import footprint  # noqa: E402  a file's sections

PRESET = 'linux-clang'
NUMBER = re.compile(r' [-+]?\d[\d,]* ')


class Unready(Exception):
    """Why nothing was measured."""


def measured(names, root, built=None):
    """{program: (its code, its constants), in bytes}, each built first, or a file of `built`."""
    if built is not None:
        files = {Path(f).name: f for f in built}
        if set(names) - files.keys():
            raise Unready('not among --built: ' + ', '.join(sorted(set(names) - files.keys())))
    elif subprocess.run([sys.executable, str(root / 'tools/check.py'), 'build', '-p', PRESET,
                         ','.join(names)], cwd=root, check=False).returncode:
        raise Unready('the programs do not build')
    else:
        files = {n: build_at.built_file(str(root / 'build' / PRESET), n) for n in names}
    out = {}
    for name in names:
        found = footprint.sections(files[name])
        out[name] = found.get('.text', 0), found.get('.rodata', 0)
    return out


def near(told, row):
    """Whether every number of the README's row `told` is within 2 % or 256 bytes of `row`'s."""
    said, now = ([int(n.replace(',', '')) for n in one.split('|')[-3:-1] if NUMBER.fullmatch(n)]
                 for one in (told, row))
    return len(said) == 2 and all(abs(a - b) <= max(256, abs(b) * 0.02) for a, b in zip(said, now))


def rows(asked, sizes):
    """The README's rows of `asked`, sizes.json's: [(text, the row)]."""
    base, out = asked['rows'][0]['over'], []
    for row in asked['rows']:
        one, other = (sizes['%s_%d' % (asked['programs'], row[k])] for k in ('part', 'over'))
        form = '{:,}' if row['over'] == base else '{:+,}'
        out.append((row['text'], '| %s | %s | %s |' % (
            row['text'], *(form.format(a - b) for a, b in zip(one, other)))))
    return out


def alike(asked, sizes):
    """A line for each two rows over one program whose code differs by less than 1 %."""
    def added(row):
        return sizes['%s_%d' % (asked['programs'], row['part'])][0] - sizes[
            '%s_%d' % (asked['programs'], row['over'])][0]
    return ['%s: %+d\n    %s: %+d' % (a['text'], added(a), b['text'], added(b))
            for a, b in itertools.combinations(asked['rows'], 2) if a['over'] == b['over'] and
            abs(added(a) - added(b)) * 100 < max(abs(added(a)), abs(added(b)))]


def compared(text, measured_rows, roughly=False):
    """README `text` with the measured rows in their places, and what was wrong there, lines.
    `roughly`: a row that is near() is right."""
    lines, wrong = text.split('\n'), []
    for name, row in measured_rows:
        at = [i for i, line in enumerate(lines) if line.startswith('| %s |' % name)]
        if len(at) != 1:
            wrong.append('%s: %s' % (name, 'no such row' if not at else '%d such rows' % len(at)))
        elif lines[at[0]] != row and not (roughly and near(lines[at[0]], row)):
            wrong.append('%s: the README says %s' % (name, lines[at[0]][len(name) + 5:]))
            lines[at[0]] = row
    return '\n'.join(lines), wrong


def main(argv, root=Path(check.ROOT)):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('component')
    how = parser.add_mutually_exclusive_group()
    how.add_argument('--write', action='store_true', help='put the rows into the README')
    how.add_argument('--built', nargs='+', metavar='PROGRAM', help='the programs; builds none')
    parser.add_argument('--alike', action='store_true', help='the rows that add the same code')
    args = parser.parse_args(argv)
    if args.alike and args.write:
        parser.error('--alike reads no README, so --write has nothing to put in')
    try:
        directory = check.component_dir(args.component, str(root))
        if not directory:
            raise Unready('no component %s' % args.component)
        spec = root / directory / 'tests/sizes.json'
        if not spec.exists():
            raise Unready('%s has no tests/sizes.json' % directory)
        asked = json.loads(spec.read_text(encoding='utf-8'))
        parts = sorted({row[k] for row in asked['rows'] for k in ('part', 'over')})
        sizes = measured(['%s_%d' % (asked['programs'], p) for p in parts], root, args.built)
        found = rows(asked, sizes)
    except Unready as why:
        print('size_table: %s' % why)
        return 2
    if args.alike:
        pairs = alike(asked, sizes)
        print('size_table: %s: %d pairs of %d rows add nearly the same code%s' % (
            directory, len(pairs), len(found), ''.join('\n  ' + pair for pair in pairs)))
        return 0
    print('\n'.join(row for _, row in found))
    readme = root / directory / 'README.md'
    new, wrong = compared(readme.read_text(encoding='utf-8'), found, args.built is not None)
    if not wrong:
        print('size_table: %s/README.md has these %d rows%s' % (
            directory, len(found), ', or nearly' if args.built else ''))
        return 0
    print('size_table: %s/README.md is old in %d of %d rows:\n  %s' % (
        directory, len(wrong), len(found), '\n  '.join(wrong)))
    if not args.write:
        print('size_table: tools/footprint/size_table.py %s --write puts them in' % args.component)
        return 1
    readme.write_text(new, encoding='utf-8')
    left = compared(new, found)[1]
    print('size_table: written' + (', but for: ' + '; '.join(left) if left else ''))
    return 1 if left else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
