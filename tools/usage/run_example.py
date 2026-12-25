#!/usr/bin/env python3
"""Runs an example and compares what it prints with a file: the test `vtr_example(... OUTPUT
examples/first.out)` registers (cmake/vtr.cmake).

    run_example.py [--status N] EXPECTED -- COMMAND [ARG...]            the test
    run_example.py [--status N] --write EXPECTED -- COMMAND [ARG...]    writes EXPECTED

Standard output must equal EXPECTED line for line and the exit status must be 0, or N. In
EXPECTED, `...` stands for any text within its line (a time, an address), and a line that is
only `...` for any lines, none included. Standard error passes through, uncompared.

An EXPECTED with no word outside its `...` checks nothing and is refused. `--write` refuses
to replace a file that holds `...`: edit that one by hand.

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
    if a.write and expected is not None and ANY in expected:
        print('run_example: %s holds `%s`: edit it by hand' % (a.expected, ANY))
        return 2
    if not a.write and expected is None:
        print('run_example: no file %s; write it with `run_example.py --write`' % a.expected)
        return 2
    if not a.write and checks_nothing(expected):
        print('run_example: %s holds no word that the output must have' % a.expected)
        return 2
    p = subprocess.run(a.command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE)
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
        with open(a.expected, 'w', encoding='utf-8') as f:
            f.write('\n'.join(lines_of(printed)) + '\n')
        print('run_example: wrote %s; read it before you commit it' % a.expected)
        return 0
    if matches(expected, printed):
        print(printed, end='')
        return 0
    print('\n'.join(difference(expected, printed)))
    print('run_example: the output is not %s' % a.expected)
    return 1


if __name__ == '__main__':
    sys.exit(main())
