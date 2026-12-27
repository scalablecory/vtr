#!/usr/bin/env python3
"""Checks that the C functions of a compiled library call none of the C functions.

    no_calls.py ARCHIVE

A compiler may make a call of memcpy out of the loop in memcpy, and the program then hangs or
eats its stack. ARCHIVE is the library as the preset compiled it. Each of the names below has to
be in it, and no code of it may refer to one: the names are weak, so that a call of one leaves a
relocation in the object file whatever the processor.
Exits 0 when that holds, 1 with a line for each fault, 2 when the archive cannot be read.
"""
import re
import subprocess
import sys

OBJDUMP = 'llvm-objdump-20'
NAMES = ('memcpy', 'memmove', 'memset', 'memcmp', 'bcmp', 'memchr', 'strlen')
_SECTION = re.compile(r'^RELOCATION RECORDS FOR \[(?P<name>[^\]]+)\]:$')
_RELOCATION = re.compile(r'^[0-9a-f]+\s+R_\S+\s+(?P<symbol>[^\s+-]+)')
_SYMBOL = re.compile(r'^[0-9a-f]+ .*\s\.text\S*\s+[0-9a-f]+\s+(?:\.hidden )?(?P<name>\S+)$')


def faults(symbols, relocations):
    """What is wrong, from `objdump -t` and `objdump -r` of the archive."""
    defined = {m.group('name') for m in map(_SYMBOL.match, symbols.splitlines()) if m}
    out = ['%s is not defined' % name for name in NAMES if name not in defined]
    section = ''
    for line in relocations.splitlines():
        head = _SECTION.match(line)
        if head:
            section = head.group('name')
            continue
        found = _RELOCATION.match(line)
        if not found or not section.startswith('.text'):
            continue
        symbol = found.group('symbol')
        if symbol in NAMES or symbol.removeprefix('.text.') in NAMES:
            out.append('%s calls %s' % (section, symbol))
    return out


def main(argv):
    if len(argv) != 1:
        print(__doc__)
        return 2
    texts = []
    for flag in ('-t', '-r'):
        run = subprocess.run([OBJDUMP, flag, argv[0]], capture_output=True, text=True)
        if run.returncode != 0:
            print('no-calls: %s: %s' % (argv[0], run.stderr.strip()))
            return 2
        texts.append(run.stdout)
    found = faults(*texts)
    for fault in found:
        print('no-calls: %s' % fault)
    if not found:
        print('no-calls: %d C functions, and none calls another' % len(NAMES))
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
