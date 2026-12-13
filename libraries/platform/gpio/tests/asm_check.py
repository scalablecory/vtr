#!/usr/bin/env python3
"""Checks the x86-64 code generated for GPIO pin accesses (gpio_asm_check).

Usage: asm_check.py COMPILER INCLUDE_DIR... -- asm_probe.cpp

Compiles the probe at -O2 and checks each function: a static pin's write or toggle is one
store of a constant to a constant address (with the right value and address), its read a
load and a bit test, and a dynamic pin's write computes its word and mask (more than one
instruction). Prints the code of a function that fails.
"""
import re
import subprocess
import sys

BASE = 0x3f200000
# function: (most instructions excluding ret, a regex every listed instruction must match)
EXPECT = {
    'probe_static_set': (1, [r'movl\s+\$%d,\s*%d\b' % (1 << 17, BASE + 0x1c)]),
    'probe_static_clear_word1': (1, [r'movl\s+\$%d,\s*%d\b' % (1 << 8, BASE + 0x28 + 4)]),
    'probe_static_toggle': (1, [r'movl\s+\$%d,\s*%d\b' % (1 << 3, BASE + 0x28)]),
    'probe_static_read': (3, [r'mov\w*\s+%d\b' % (BASE + 0x34)]),
}
AT_LEAST = {'probe_dynamic_set': 3}


def functions(asm):
    out, name = {}, None
    for line in asm.splitlines():
        m = re.match(r'^([A-Za-z_][\w.]*):', line)
        if m:
            name = m.group(1)
            out[name] = []
            continue
        s = line.strip()
        if name is None or not s or s.startswith(('.', '#', '//')):
            continue
        out[name].append(s)
    return out


def main():
    sep = sys.argv.index('--')
    cxx, incs, src = sys.argv[1], sys.argv[2:sep], sys.argv[sep + 1]
    cmd = [cxx, '-std=c++23', '-O2', '-S', '-o', '-', '-fno-asynchronous-unwind-tables',
           '-fcf-protection=none', '-ffp-contract=off', '-fno-pic', '-mcmodel=small']
    for i in incs:
        cmd += ['-I', i]
    r = subprocess.run(cmd + [src], capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stderr)
        return 1
    fns = functions(r.stdout)
    bad = 0
    for name, (limit, patterns) in EXPECT.items():
        body = [i for i in fns.get(name, []) if not i.startswith('ret')]
        ok = name in fns and 0 < len(body) <= limit and \
            all(any(re.search(p, i) for i in body) for p in patterns) and \
            not any(i.startswith(('call', 'j')) for i in body)
        print('%s %s: %s' % ('ok ' if ok else 'BAD', name, '; '.join(body)))
        bad += not ok
    for name, least in AT_LEAST.items():
        body = [i for i in fns.get(name, []) if not i.startswith('ret')]
        ok = len(body) >= least
        print('%s %s: %s' % ('ok ' if ok else 'BAD', name, '; '.join(body)))
        bad += not ok
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
