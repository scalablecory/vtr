#!/usr/bin/env python3
"""Footprint tooling (design/pay-for-use.md).

  footprint.py report BINARY...                  section sizes per binary
  footprint.py check BINARY [--forbid REGEX]... [--require REGEX]... [--no-init-array]
                                                 symbol checks; exits 1 on violation
  footprint.py diff A B                          symbols present in one binary only
"""
import argparse
import re
import subprocess
import sys

NM = 'llvm-nm-20'
SIZE = 'llvm-size-20'
READELF = 'llvm-readelf-20'


def symbols(binary):
    out = subprocess.run([NM, '-C', '--defined-only', binary], capture_output=True, text=True,
                         check=True).stdout
    syms = []
    for line in out.splitlines():
        parts = line.split(' ', 2)
        if len(parts) == 3:
            syms.append((parts[1], parts[2]))
    return syms


def sections(binary):
    out = subprocess.run([SIZE, '-A', binary], capture_output=True, text=True, check=True).stdout
    res = {}
    for line in out.splitlines()[2:]:
        parts = line.split()
        if len(parts) >= 2 and parts[0].startswith('.') and not parts[0].startswith('.debug'):
            res[parts[0]] = int(parts[1])
    return res


def report(binaries):
    for b in binaries:
        s = sections(b)
        text = s.get('.text', 0)
        ro = sum(v for k, v in s.items() if k.startswith('.rodata'))
        data = s.get('.data', 0) + s.get('.data.rel.ro', 0)
        bss = s.get('.bss', 0)
        print('%-60s text %8d  rodata %8d  data %8d  bss %8d' % (b, text, ro, data, bss))


def check(binary, forbid, require, no_init_array):
    syms = symbols(binary)
    bad = 0
    for pat in forbid:
        rx = re.compile(pat)
        hits = [n for _, n in syms if rx.search(n)]
        if hits:
            bad += 1
            print('footprint: %s links forbidden symbols matching %r, e.g.:' % (binary, pat))
            for h in hits[:5]:
                print('    ' + h)
    for pat in require:
        rx = re.compile(pat)
        if not any(rx.search(n) for _, n in syms):
            bad += 1
            print('footprint: %s has no symbol matching %r (check is vacuous)' % (binary, pat))
    if no_init_array:
        s = sections(binary)
        if s.get('.init_array', 0):
            bad += 1
            print('footprint: %s has a non-empty .init_array (%d bytes)' % (binary, s['.init_array']))
    print('footprint: %s: %s' % (binary, 'ok' if not bad else '%d violation(s)' % bad))
    return 1 if bad else 0


def diff(a, b):
    sa = {n for _, n in symbols(a)}
    sb = {n for _, n in symbols(b)}
    for n in sorted(sa - sb):
        print('- ' + n)
    for n in sorted(sb - sa):
        print('+ ' + n)


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest='cmd', required=True)
    r = sub.add_parser('report')
    r.add_argument('binaries', nargs='+')
    c = sub.add_parser('check')
    c.add_argument('binary')
    c.add_argument('--forbid', action='append', default=[])
    c.add_argument('--require', action='append', default=[])
    c.add_argument('--no-init-array', action='store_true')
    d = sub.add_parser('diff')
    d.add_argument('a')
    d.add_argument('b')
    args = ap.parse_args()
    if args.cmd == 'report':
        report(args.binaries)
        return 0
    if args.cmd == 'check':
        return check(args.binary, args.forbid, args.require, args.no_init_array)
    diff(args.a, args.b)
    return 0


if __name__ == '__main__':
    sys.exit(main())
