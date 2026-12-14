#!/usr/bin/env python3
"""Checks the DMA barriers' code and their use (barrier_asm_check, decision 0095).

Usage: asm_check.py CLANG VTR_ROOT barrier_asm_probe.cpp

1. Compiles the probe with clang-20 at -O2 for AArch64, x86-64, RV32 and Armv8-M and
   checks each barrier's instructions: on AArch64 dmb oshst, dmb oshld, dmb osh (never an
   inner-shareable or full-system one); on x86-64 nothing, nothing, mfence; on RISC-V
   fence w,ow, fence ir,iorw, fence iorw,iorw; on Armv8-M dmb sy. On AArch64 it also
   checks the virtqueue's publish, notification check and used-index read, as compiled.
2. Scans the include trees of every hal/ component whose vtr_library DEPS name barrier:
   none may order for its device any other way (a C++ fence, or its own dmb, dsb or
   mfence). TCG and the register models cannot tell an inner-shareable barrier from an
   outer-shareable one, so this is what keeps the one idiom.
Prints one line per check.
"""
import glob
import os
import re
import subprocess
import sys

TARGETS = {
    'aarch64': (['--target=aarch64-linux-gnu', '-mstrict-align', '-DVTR_PROBE_VIRTIO'], {
        'probe_wmb': ['dmb\toshst'],
        'probe_rmb': ['dmb\toshld'],
        'probe_mb': ['dmb\tosh'],
    }),
    'x86_64': (['--target=x86_64-linux-gnu'], {
        'probe_wmb': [],
        'probe_rmb': [],
        'probe_mb': ['mfence'],
    }),
    'riscv32': (['--target=riscv32-unknown-elf', '-march=rv32imac'], {
        'probe_wmb': ['fence\tw, ow'],
        'probe_rmb': ['fence\tir, iorw'],
        'probe_mb': ['fence'],  # fence iorw, iorw, printed in its short form
    }),
    'armv8m': (['--target=thumbv8m.main-none-eabi'], {
        'probe_wmb': ['dmb\tsy'],
        'probe_rmb': ['dmb\tsy'],
        'probe_mb': ['dmb\tsy'],
    }),
}
# AArch64 driver paths: the barriers each must contain, in order.
VIRTIO = {
    'probe_virtio_publish': ['dmb\toshld', 'dmb\toshst'],
    'probe_virtio_needs_notify': ['dmb\tosh'],
    'probe_virtio_has_used': ['dmb\toshld'],
}
BARRIER = re.compile(r'^(dmb|dsb|mfence|lfence|sfence|fence)\b')
FORBIDDEN = re.compile(r'atomic_thread_fence|atomic_signal_fence|"\s*(dmb|dsb|mfence|fence)\b')


def norm(s):
    return re.sub(r'\s+', '\t', s.strip(), count=1).replace(',', ', ').replace(',  ', ', ')


def functions(asm):
    out, name = {}, None
    for line in asm.splitlines():
        m = re.match(r'^([A-Za-z_][\w.]*):', line)
        if m:
            name = m.group(1)
            out[name] = []
            continue
        s = line.split('//')[0].split('@')[0].split('#')[0].strip()
        if name is None or not s or s.startswith('.'):
            continue
        out[name].append(norm(s))
    return out


def compile_probe(clang, root, src, flags):
    incs = sorted(glob.glob(os.path.join(root, 'libraries', '*', '*', 'include')))
    incs += [os.path.join(root, 'hal', 'barrier', 'include'),
             os.path.join(root, 'hal', 'virtio', 'include')]
    # Exceptions and RTTI stay on, as in every build (decision 0096).
    cmd = [clang, '-std=c++23', '-O2', '-S', '-o', '-', '-ffreestanding',
           '-fno-asynchronous-unwind-tables', '-ffp-contract=off'] + flags
    for i in incs:
        cmd += ['-I', i]
    r = subprocess.run(cmd + [src], capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stderr)
        return None
    return functions(r.stdout)


def check_barriers(name, body, want):
    got = [i for i in body if BARRIER.match(i)]
    return got == want, got


def users(root):
    out = []
    for cm in sorted(glob.glob(os.path.join(root, 'hal', '*', 'CMakeLists.txt'))):
        text = open(cm).read()
        for m in re.finditer(r'vtr_library\((.*?)\)', text, re.S):
            deps = re.search(r'\bDEPS\b(.*)', m.group(1), re.S)
            if deps and re.search(r'(^|\s)barrier(\s|$)', deps.group(1)):
                out.append(os.path.dirname(cm))
    return out


def main():
    clang, root, src = sys.argv[1], sys.argv[2], sys.argv[3]
    bad = 0
    for target, (flags, expect) in TARGETS.items():
        fns = compile_probe(clang, root, src, flags)
        if fns is None:
            print('BAD %s: does not compile' % target)
            bad += 1
            continue
        checks = dict(expect)
        if target == 'aarch64':
            checks.update(VIRTIO)
        for name, want in checks.items():
            ok, got = check_barriers(name, fns.get(name, []), want)
            ok = ok and name in fns
            print('%s %s %s: %s' % ('ok ' if ok else 'BAD', target, name, '; '.join(got) or '-'))
            bad += not ok
    drivers = users(root)
    if not drivers:
        print('BAD no hal component depends on barrier')
        bad += 1
    for d in drivers:
        hits, calls = [], 0
        for path in glob.glob(os.path.join(d, 'include', '**', '*.hpp'), recursive=True):
            for i, line in enumerate(open(path, errors='replace'), 1):
                code = line.split('//', 1)[0]
                if FORBIDDEN.search(code):
                    hits.append('%s:%d' % (os.path.relpath(path, root), i))
                calls += len(re.findall(r'\bbarrier::dma_[wr]?mb\(\)', code))
        if calls == 0:
            hits.append('depends on barrier and calls none')
        print('%s %s: %s' % ('ok ' if not hits else 'BAD', os.path.relpath(d, root),
                             ', '.join(hits) if hits else 'barriers only through vtr/barrier'))
        bad += bool(hits)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
