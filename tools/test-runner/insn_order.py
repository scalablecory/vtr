#!/usr/bin/env python3
"""Checks instruction order inside one function of a linked image.

  insn_order.py IMAGE --function SUBSTR --first REGEX --then REGEX

Passes when the function (the one demangled symbol containing SUBSTR) has an instruction
matching --first, and one matching --then after it, with no --then before the first
--first. For ordering that no emulator run can show: QEMU's TCG takes interrupts only
between translation blocks, so a window inside one block (the RV32 idle wait's check and
WFI, review RV-3) is reachable on hardware and never under QEMU.
"""
import argparse
import re
import subprocess
import sys

OBJDUMP = 'llvm-objdump-20'


def function_body(image, substr):
    out = subprocess.run([OBJDUMP, '-d', '-C', '--no-show-raw-insn', image],
                         capture_output=True, text=True, check=True).stdout
    bodies, name, lines = {}, None, []
    for line in out.splitlines():
        m = re.match(r'^[0-9a-f]+ <(.*)>:$', line)
        if m:
            if name is not None:
                bodies[name] = lines
            name, lines = m.group(1), []
        elif name is not None and line.strip():
            lines.append(line.strip())
    if name is not None:
        bodies[name] = lines
    hits = [n for n in bodies if substr in n]
    if len(hits) != 1:
        sys.exit('insn_order: %d functions match %r: %s' % (len(hits), substr, hits[:5]))
    return hits[0], bodies[hits[0]]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('image')
    ap.add_argument('--function', required=True)
    ap.add_argument('--first', required=True)
    ap.add_argument('--then', required=True)
    a = ap.parse_args()
    name, body = function_body(a.image, a.function)
    first = next((i for i, l in enumerate(body) if re.search(a.first, l)), None)
    then = next((i for i, l in enumerate(body) if re.search(a.then, l)), None)
    if first is None or then is None or then < first:
        print('insn_order: in %s, %r (at %s) does not precede %r (at %s)'
              % (name, a.first, first, a.then, then))
        return 1
    print('insn_order: in %s, %r precedes %r' % (name, body[first], body[then]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
