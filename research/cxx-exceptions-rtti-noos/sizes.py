#!/usr/bin/env python3
"""Per-image allocated section sizes for every .elf image in the five no-OS build trees
(unwind-table-sizes.md). usage: sizes.py ROOT OUT.json, ROOT the checkout."""
import json
import os
import re
import subprocess
import sys

ROOT, OUT = sys.argv[1], sys.argv[2]
PRESETS = ['kvm-x86_64', 'qemu-aarch64', 'qemu-aarch64-kernel', 'qemu-riscv32', 'qemu-cortex-m']
UNWIND = ('.eh_frame', '.eh_frame_hdr', '.ARM.exidx', '.ARM.extab', '.gcc_except_table')
SECTION = re.compile(r'\s*\[\s*\d+\]\s+(\S+)\s+(\S+)\s+[0-9a-f]+\s+[0-9a-f]+\s+'
                     r'([0-9a-f]+)\s+[0-9a-f]+\s+([A-Za-z]*)\s')
res = {}
for preset in PRESETS:
    base = os.path.join(ROOT, 'build', preset)
    for dirpath, _, files in os.walk(base):
        if 'CMakeFiles' in dirpath:
            continue
        for f in files:
            if not f.endswith('.elf'):
                continue
            out = subprocess.run(['llvm-readelf-20', '-S', '-W', os.path.join(dirpath, f)],
                                 capture_output=True, text=True).stdout
            text = rodata = unwind = alloc = 0
            for line in out.splitlines():
                m = SECTION.match(line)
                if not m:
                    continue
                name, kind, size, flags = m.group(1), m.group(2), int(m.group(3), 16), m.group(4)
                if 'A' not in flags or kind == 'NOBITS':
                    continue
                alloc += size
                if name.startswith(UNWIND):
                    unwind += size
                elif name.startswith('.text') or name == '.vectors':
                    text += size
                elif name.startswith('.rodata'):
                    rodata += size
            res['%s/%s' % (preset, f[:-4])] = {'text': text, 'rodata': rodata, 'unwind': unwind,
                                               'alloc': alloc}
with open(OUT, 'w') as f:
    json.dump(res, f, indent=1, sort_keys=True)
print(len(res), 'images')
