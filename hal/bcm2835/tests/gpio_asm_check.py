#!/usr/bin/env python3
"""Checks the AArch64 code generated for BCM2835 GPIO pin accesses (bcm2835_gpio_asm_check).

Usage: gpio_asm_check.py CLANG VTR_ROOT gpio_asm_probe.cpp

Compiles the probe for aarch64-linux-gnu at -O2 (the kernel-image profile's compiler and
target) with every library's include directory, and checks each function: a static pin's
write over the run-time base is the load of the base, a move of the constant mask and one
store at the constant register offset; with a fixed base, the mask and the address built
from constants and one store; a static read is a load at GPLEV0's offset and a bit
extract; a run-time pin's write computes its word and mask (more instructions). Prints the
code of every function.

Mirrored in hal/rp1/tests/rp1_gpio_asm_check.py: change both.
"""
import glob
import os
import re
import subprocess
import sys

# function: (most instructions excluding ret, regexes each of which some instruction matches)
EXPECT = {
    'probe_static_set': (3, [r'^mov\s+w\d+, #131072\b', r'^str\s+w\d+, \[x\d+, #28\]$']),
    'probe_static_clear_word1': (3, [r'^mov\s+w\d+, #256\b', r'^str\s+w\d+, \[x\d+, #44\]$']),
    'probe_static_read': (3, [r'^ldr\s+w\d+, \[x\d+, #52\]$', r'^ubfx\s+w0, w\d+, #17, #1$']),
    'probe_fixed_set': (4, [r'^mov\s+w\d+, #131072\b', r'^str\s+w\d+, \[x\d+\]$']),
}
AT_LEAST = {'probe_dynamic_set': 5}
BRANCHES = {'b', 'bl', 'blr', 'br', 'cbz', 'cbnz', 'tbz', 'tbnz'}


def functions(asm):
    out, name = {}, None
    for line in asm.splitlines():
        m = re.match(r'^([A-Za-z_][\w.]*):', line)
        if m:
            name = m.group(1)
            out[name] = []
            continue
        s = line.split('//')[0].strip()
        if name is None or not s or s.startswith('.'):
            continue
        out[name].append(s)
    return out


def main():
    clang, root, src = sys.argv[1], sys.argv[2], sys.argv[3]
    incs = sorted(glob.glob(os.path.join(root, 'libraries', '*', '*', 'include')))
    incs.append(os.path.join(root, 'hal', 'bcm2835', 'include'))
    cmd = [clang, '--target=aarch64-linux-gnu', '-std=c++23', '-O2', '-S', '-o', '-',
           '-ffreestanding', '-fno-exceptions', '-fno-rtti', '-fno-asynchronous-unwind-tables',
           '-ffp-contract=off', '-mstrict-align']
    for i in incs:
        cmd += ['-I', i]
    r = subprocess.run(cmd + [src], capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stderr)
        return 1
    fns = functions(r.stdout)
    bad = 0
    for name, (limit, patterns) in EXPECT.items():
        body = [i for i in fns.get(name, []) if i != 'ret']
        ok = name in fns and 0 < len(body) <= limit and \
            all(any(re.search(p, i) for i in body) for p in patterns) and \
            sum(i.startswith('str') for i in body) <= 1 and \
            not any(i.split()[0] in BRANCHES or i.startswith('b.') for i in body)
        print('%s %s: %s' % ('ok ' if ok else 'BAD', name, '; '.join(body)))
        bad += not ok
    for name, least in AT_LEAST.items():
        body = [i for i in fns.get(name, []) if i != 'ret']
        ok = len(body) >= least
        print('%s %s: %s' % ('ok ' if ok else 'BAD', name, '; '.join(body)))
        bad += not ok
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
