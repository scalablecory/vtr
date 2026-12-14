#!/usr/bin/env python3
"""Sums a GNU ld link map's input sections per object of the archives named, by output
section kind (.text, .rodata, .data, .bss, .ARM.exidx, .ARM.extab), and in total.
Discarded input sections and sections at address 0 (debug, attributes) are left out.

Usage: map_sizes.py MAP PATTERN...   e.g.
  map_sizes.py build/qemu-cortex-m/unwind_frames.map libvtr_unwind.a libvtr_cxxabi.a \
      unwind_registers
"""
import re
import sys
from collections import defaultdict

LINE = re.compile(r'^\s+(\S+)?\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+\.(?:a\(\S+\)|o|obj))\s*$')
KINDS = ('.ARM.exidx', '.ARM.extab', '.text', '.rodata', '.data', '.bss')


def kind(name):
    return next((k for k in KINDS if name.startswith(k)), None)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    path, patterns = sys.argv[1], sys.argv[2:]
    rows = defaultdict(lambda: defaultdict(int))
    pending = None
    discarded = False
    for raw in open(path, errors='replace'):
        if raw.startswith('Discarded input sections'):
            discarded = True
        elif raw.startswith(('Memory Configuration', 'Linker script and memory map')):
            discarded = False
        if discarded:
            continue
        line = raw.rstrip('\n')
        m = LINE.match(line)
        if not m:
            s = line.strip()
            pending = s if s.startswith('.') and len(s.split()) == 1 else None
            continue
        name, address, size, source = m.group(1) or pending, int(m.group(2), 16), \
            int(m.group(3), 16), m.group(4)
        pending = None
        pattern = next((p for p in patterns if p in source), None)
        section = kind(name or '')
        if pattern is None or section is None or address == 0 or size == 0:
            continue
        obj = source.split('(')[1].rstrip(')') if '(' in source else source.split('/')[-1]
        rows[(pattern, obj)][section] += size
    total = defaultdict(int)
    for key in sorted(rows):
        print('%-50s %s' % (' '.join(key), ' '.join('%s=%d' % kv for kv in sorted(rows[key].items()))))
        for section, size in rows[key].items():
            total[section] += size
    print('total', ' '.join('%s=%d' % kv for kv in sorted(total.items())))
    return 0


if __name__ == '__main__':
    sys.exit(main())
