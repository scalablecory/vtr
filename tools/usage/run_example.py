#!/usr/bin/env python3
"""Runs an example and compares what it prints with a file: the test `vtr_example(... OUTPUT
examples/first.out)` registers (cmake/vtr.cmake).

    run_example.py [--status N] EXPECTED -- COMMAND [ARG...]            the test
    run_example.py [--status N] --write EXPECTED -- COMMAND [ARG...]    writes EXPECTED

Standard output must equal EXPECTED line for line and the exit status must be 0, or N. In
EXPECTED, `...` stands for any text within its line (a time, an address), and a line that is
only `...` for any lines, none included. Standard error passes through, uncompared.

An EXPECTED with no word outside its `...` checks nothing and is refused. `--write` keeps each
`...` whose line still matches what is printed, and one that is a line where the lines around it
do; it names the others, whose lines hold what this one run printed: put the `...` back by hand.

A COMMAND that cannot run on this machine exits with 77 after a last line `SKIP: why`, and so
does this; the test's SKIP_RETURN_CODE has to be 77 then, or it fails.

Where qemu's user mode runs the program, the line that qemu itself prints when a signal ends
one (`qemu: uncaught target signal 6 (Aborted) - core dumped`) is left out of the output.

Exit: 0 it printed that, 1 it did not or failed, 2 EXPECTED is missing or checks nothing, 77
it was skipped."""
import argparse
import difflib
import os
import re
import subprocess
import sys

ANY = '...'
LOST = 'run_example: a `...` lost its place: '  # what --write says before the old line
SHOWN = 80  # lines of a difference shown
SKIPPED = 77  # the exit status of a skipped test


def lines_of(text):
    """The lines of an output, without the CR of a Windows program or blank lines at the end."""
    lines = [line.rstrip('\r') for line in text.split('\n')]
    while lines and not lines[-1]:
        lines.pop()
    return lines


def emulated(command):
    """Whether qemu's user mode runs the program: itself, or the one word for it that
    vtr_example gives a driver."""
    return any(os.path.basename(word).startswith('qemu-') or
               os.path.basename(os.path.dirname(word)) == 'emulated' for word in command)


def without_qemu(text):
    """The output without the line that qemu's user mode adds when a signal ends the program."""
    return re.sub(r'(?m)^qemu: uncaught target signal \d+ \([^\n]*\) - (?:not )?core dumped\r?\n',
                  '', text)


def checks_nothing(expected):
    """Whether an expected output would match almost any: it has no word but its `...`."""
    return not re.search(r'\w', expected.replace(ANY, ''))


def line_matches(pattern, line):
    rx = '.*'.join(re.escape(part) for part in pattern.split(ANY))
    return re.fullmatch(rx, line) is not None


def matches(expected, printed):
    """Whether the printed text is what the expected one describes."""
    want, got = lines_of(expected), lines_of(printed)
    # reach: the counts of printed lines that the expected lines so far can account for.
    reach = {0}
    for pattern in want:
        if pattern.strip() == ANY:
            reach = set(range(min(reach), len(got) + 1))
        else:
            reach = {n + 1 for n in reach if n < len(got) and line_matches(pattern, got[n])}
        if not reach:
            return False
    return len(got) in reach


def difference(expected, printed):
    """The two texts as a diff, a line that its pattern matches shown as equal."""
    want, got = lines_of(expected), lines_of(printed)
    want = [next((g for g in got if line_matches(w, g)), w) if ANY in w else w for w in want]
    out = list(difflib.unified_diff(want, got, 'expected', 'printed', lineterm=''))
    return out[:SHOWN] + (['(%d more lines)' % (len(out) - SHOWN)] if len(out) > SHOWN else [])


def renewed(expected, printed):
    """(the printed text with each `...` of `expected` whose line still matches, or between whose
    neighbors nothing else stands; the lines with one that have no place in it any more)."""
    want, got = lines_of(expected), lines_of(printed)
    if matches(expected, printed):
        return expected, []

    def same(i, j):
        return want[i].strip() != ANY and line_matches(want[i], got[j])
    # longest[i][j]: how many lines of want[i:] and got[j:] are the same, in order.
    longest = [[0] * (len(got) + 1) for _ in range(len(want) + 1)]
    for i in reversed(range(len(want))):
        for j in reversed(range(len(got))):
            longest[i][j] = longest[i + 1][j + 1] + 1 if same(i, j) else max(
                longest[i + 1][j], longest[i][j + 1])
    pairs, i, j = [(-1, -1)], 0, 0
    while i < len(want) and j < len(got):
        if same(i, j):
            pairs.append((i, j))
            i, j = i + 1, j + 1
        elif longest[i + 1][j] >= longest[i][j + 1]:
            i += 1
        else:
            j += 1
    out, lost = [], []
    for (i, j), (next_i, next_j) in zip(pairs, pairs[1:] + [(len(want), len(got))]):
        between = want[i + 1:next_i]
        if between and all(line.strip() == ANY for line in between):
            out += between
        else:
            out += got[j + 1:next_j]
            lost += [line for line in between if ANY in line]
        out += want[next_i:next_i + 1]
    return '\n'.join(out) + '\n', lost


def read(path):
    try:
        with open(path, encoding='utf-8') as f:
            return f.read()
    except FileNotFoundError:
        return None


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('--write', action='store_true', help='write EXPECTED from this run')
    ap.add_argument('--status', type=int, default=0, metavar='N',
                    help='the exit status it must have (0)')
    ap.add_argument('expected', metavar='EXPECTED')
    ap.add_argument('command', nargs='+', metavar='COMMAND')
    a = ap.parse_args(argv)
    expected = read(a.expected)
    if not a.write and expected is None:
        print('run_example: no file %s; write it with `run_example.py --write`' % a.expected)
        return 2
    if not a.write and checks_nothing(expected):
        print('run_example: %s holds no word that the output must have' % a.expected)
        return 2
    # Who runs the test may set it for the tests' scripts (check.py does), and a reader's shell has
    # none: with it Python's web server says a line more, and a driver's prints come before those of
    # the program that it starts.
    env = {k: v for k, v in os.environ.items() if k != 'PYTHONUNBUFFERED'}
    p = subprocess.run(a.command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, env=env)
    printed = p.stdout.decode('utf-8', 'replace')
    if emulated(a.command):
        printed = without_qemu(printed)
    last = ([''] + lines_of(printed))[-1]
    if p.returncode == SKIPPED and last.startswith('SKIP: '):
        print(printed, end='')
        return SKIPPED
    if p.returncode != a.status:
        print(printed, end='')
        print('run_example: exit status %d, not %d' % (p.returncode, a.status))
        return 1
    if a.write:
        text, lost = '\n'.join(lines_of(printed)) + '\n', []
        if ANY in (expected or ''):
            text, lost = renewed(expected, printed)
        with open(a.expected, 'w', encoding='utf-8') as f:
            f.write(text)
        print('run_example: wrote %s; read it before you commit it' % a.expected)
        for line in lost:
            print('%s%s' % (LOST, line))
        return 0
    if matches(expected, printed):
        print(printed, end='')
        return 0
    print('\n'.join(difference(expected, printed)))
    print('run_example: the output is not %s; when the new one is right, tools/usage/usage.py '
          'output TEST writes it, TEST being this test\'s name' % a.expected)
    return 1


if __name__ == '__main__':
    sys.exit(main())
