#!/usr/bin/env python3
"""Footprint tooling (design/pay-for-use.md).

  footprint.py report BINARY...                  section sizes per binary
  footprint.py check BINARY [--forbid REGEX]... [--require REGEX]... [--no-init-array]
                                                 symbol checks; exits 1 on violation
  footprint.py diff A B                          symbols present in one binary only
  footprint.py consumer BINARY --component C --manifest M
                                                 a library's minimal consumer (its example)
                                                 links nothing from libraries outside C's
                                                 dependency closure; exits 1 on violation
"""
import argparse
import json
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


# The symbol namespace of each component whose namespace is its own. Components in the root
# namespace (core, buffer, coro, pools) cannot be told apart by symbol and are left out.
NAMESPACES = {
    'acpi': r'vtr::acpi::', 'allocators': r'vtr::alloc::', 'async-io': r'vtr::io::',
    'dhcp': r'vtr::dhcp::', 'ethernet': r'vtr::ethernet::', 'executor': r'vtr::exec::',
    'http': r'vtr::http::', 'ip': r'vtr::ip::', 'mdns': r'vtr::(mdns|dns)::',
    'netstack': r'vtr::net::', 'pci': r'vtr::pci::', 'random': r'vtr::random::',
    'simulation': r'vtr::sim::', 'sync': r'vtr::sync::', 'tcp': r'vtr::tcp::',
    'telemetry': r'vtr::telemetry::', 'time': r'vtr::time::', 'udp': r'vtr::udp::',
    'uring': r'vtr::uring::', 'virtio': r'vtr::virtio::', 'x86_64-uefi': r'vtr::platform::',
    'aarch64-uefi': r'vtr::platform::', 'mps2-an505': r'vtr::platform::',
    'cortex_m': r'vtr::cortex_m::',
    'wide': r'vtr::wide::', 'fmath': r'vtr::fmath::', 'linalg': r'vtr::linalg::',
    'timebase': r'vtr::timebase::', 'robust': r'vtr::robust::',
    'estimation': r'vtr::estimation::', 'servo': r'vtr::servo::',
    'clocksim': r'vtr::clocksim::', 'gpsdo': r'vtr::gpsdo::', 'stability': r'vtr::stability::',
    'color': r'vtr::color::', 'ntp': r'vtr::ntp::', 'core-cache': r'vtr::core_cache::',
    'machine': r'vtr::machine::', 'topology': r'vtr::topology::', 'regs': r'vtr::regs::',
    'devicetree': r'vtr::devicetree::',
    'uefi': r'vtr::uefi::', 'x86_64': r'vtr::x86_64::', 'aarch64': r'vtr::aarch64::',
}
# Implementation components that share their contract's namespace.
SHARED = {'allocators-hosted': 'allocators', 'random-linux': 'random',
          'topology-linux': 'topology'}
# Components a consumer gate cannot tell apart by symbol: the root namespace (core, buffer,
# coro, pools) and the build's own tools.
UNTRACKED = {'core', 'buffer', 'coro', 'pools', 'bench', 'testing'}


def unclassified(comps):
    """Manifest components in none of the tables above. Each must be classified: one left
    out is never forbidden, so a consumer gate silently passes when it links it (ntp,
    core-cache, machine and topology were, until the 2026-12-09 review)."""
    return sorted(c for c in comps if c not in NAMESPACES and c not in SHARED
                  and c not in UNTRACKED)


def consumer(binary, component, manifest, extra):
    comps = {c['name']: c for c in json.load(open(manifest))}
    missing = unclassified(comps)
    if missing:
        print('footprint: components with no namespace entry in tools/footprint/footprint.py '
              '(NAMESPACES, SHARED or UNTRACKED): ' + ', '.join(missing))
        return 1
    closure, todo = set(), [component] + list(extra)
    while todo:
        c = todo.pop()
        if c in closure:
            continue
        if c not in comps:
            print('footprint: %s is not in the build manifest %s' % (c, manifest))
            return 1
        closure.add(c)
        todo.extend(comps[c]['deps'])
    closure |= {SHARED[c] for c in closure if c in SHARED}
    forbid = [rx for name, rx in NAMESPACES.items() if name not in closure]
    print('footprint: %s is a consumer of %s (closure: %s)' % (binary, component,
                                                              ', '.join(sorted(closure))))
    return check(binary, forbid, [], False)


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
    u = sub.add_parser('consumer')
    u.add_argument('binary')
    u.add_argument('--component', required=True)
    u.add_argument('--manifest', required=True)
    u.add_argument('--also', action='append', default=[],
                   help='other components the example uses on purpose (e.g. an executor)')
    args = ap.parse_args()
    if args.cmd == 'consumer':
        return consumer(args.binary, args.component, args.manifest, args.also)
    if args.cmd == 'report':
        report(args.binaries)
        return 0
    if args.cmd == 'check':
        return check(args.binary, args.forbid, args.require, args.no_init_array)
    diff(args.a, args.b)
    return 0


if __name__ == '__main__':
    sys.exit(main())
