#!/usr/bin/env python3
"""Checks the x86-64 code generated for typed register accesses (regs_asm_check).

Usage: asm_check.py COMPILER INCLUDE_DIR asm_probe.cpp

Compiles the probe at -O2 and counts each function's instructions: a statically selected
write must be the volatile store and nothing else, a clear one store of the field's bit,
a field set one load, at most two bit operations and one store. Prints the code of a
function that fails.
"""
import re
import subprocess
import sys

EXPECT = {
    # function: (allowed instruction count excluding ret, required mnemonics in order)
    'probe_write': (1, ['mov']),
    'probe_clear': (1, ['mov']),
    'probe_set': (4, ['mov', 'mov']),
    'probe_set_values': (4, ['mov', 'mov']),
    'probe_runtime': (1, ['mov']),
}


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
    cxx, inc, src = sys.argv[1:4]
    r = subprocess.run([cxx, '-std=c++23', '-O2', '-S', '-o', '-', '-I', inc,
                        '-fno-asynchronous-unwind-tables', '-fcf-protection=none',
                        '-ffp-contract=off', src], capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stderr)
        return 1
    fns = functions(r.stdout)
    bad = 0
    for name, (limit, required) in EXPECT.items():
        body = [i for i in fns.get(name, []) if not i.startswith('ret')]
        mnems = [i.split()[0] for i in body]
        it = iter(mnems)
        ordered = all(any(m.startswith(req) for m in it) for req in required)
        if name not in fns or len(body) > limit or not ordered or \
                any(m.startswith('call') or m.startswith('j') for m in mnems):
            print('%s: %d instructions (at most %d, with %s):' % (name, len(body), limit,
                                                                  required))
            for i in body:
                print('    ' + i)
            bad += 1
        else:
            print('%s: %s' % (name, '; '.join(body)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
