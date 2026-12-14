#!/usr/bin/env python3
"""Section groups of images and the bytes of the in-tree unwinder and C++ runtime in
them, for e7-image-sizes.md (13j's E7).

    e7_sizes.py measure OUT.json ELF...     one entry per image, keyed by its last two
                                            path parts (the preset is the build tree)
    e7_sizes.py compare A.json B.json [C.json]   Markdown rows, A -> B (-> C)

Groups as in e6-image-sizes.md: text (.text*), rodata, data, unwind tables (.eh_frame,
.eh_frame_hdr, .ARM.exidx, .ARM.extab), LSDAs (.gcc_except_table), bss; "image" is all
of them but bss. "unwinder" sums the sizes llvm-nm-20 gives the symbols of
`vtr::unwind` and `_Unwind_*`; "runtime" those of `vtr::cxxabi`, `__cxa_*` and the
personality routines. Sizes do not depend on load."""
import json
import re
import subprocess
import sys

SECTION = re.compile(r'\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)\s')
UNWIND = ('.eh_frame', '.eh_frame_hdr', '.ARM.exidx', '.ARM.extab')
UNWINDER = re.compile(r'vtr::unwind::|^_Unwind_|__aeabi_unwind_cpp')
RUNTIME = re.compile(r'vtr::cxxabi::|^__cxa_|__gxx_personality|^std::(rethrow_exception|'
                     r'current_exception|__exception_ptr)')


def group(name):
    if name in UNWIND:
        return 'unwind'
    if name == '.gcc_except_table':
        return 'lsda'
    for prefix, kind in (('.text', 'text'), ('.rodata', 'rodata'), ('.data', 'data'),
                         ('.sdata', 'data'), ('.got', 'data'), ('.init_array', 'data'),
                         ('.bss', 'bss'), ('.sbss', 'bss')):
        if name.startswith(prefix):
            return kind
    return None


def measure(path):
    out = subprocess.run(['llvm-readelf-20', '-S', '-W', path], capture_output=True,
                         text=True, check=True).stdout
    sizes = dict.fromkeys(('text', 'rodata', 'data', 'unwind', 'lsda', 'bss'), 0)
    for line in out.splitlines():
        m = SECTION.match(line)
        if m and group(m.group(1)):
            sizes[group(m.group(1))] += int(m.group(2), 16)
    nm = subprocess.run(['llvm-nm-20', '-C', '-S', '--defined-only', path],
                        capture_output=True, text=True, check=True).stdout
    sizes['unwinder'] = sizes['runtime'] = 0
    for line in nm.splitlines():
        parts = line.split(None, 3)
        if len(parts) < 4 or parts[2] not in 'tTwW':
            continue
        size = int(parts[1], 16)
        if UNWINDER.search(parts[3]):
            sizes['unwinder'] += size
        elif RUNTIME.search(parts[3]):
            sizes['runtime'] += size
    sizes['image'] = sum(sizes[k] for k in ('text', 'rodata', 'data', 'unwind', 'lsda'))
    return sizes


def main():
    if sys.argv[1] == 'measure':
        res = {}
        for path in sys.argv[3:]:
            parts = path.split('/')
            key = parts[parts.index('build') + 1] + '/' + parts[-1].removesuffix('.elf') \
                if 'build' in parts else parts[-1]
            res[key] = measure(path)
        with open(sys.argv[2], 'w') as f:
            json.dump(res, f, indent=1, sort_keys=True)
        return 0
    tables = []
    for p in sys.argv[2:]:
        with open(p) as f:
            tables.append(json.load(f))
    fields = ('text', 'unwind', 'lsda', 'unwinder', 'runtime', 'image')
    print('| Image | ' + ' | '.join(fields) + ' | delta |')
    print('|---|' + '---|' * (len(fields) + 1))
    for key in sorted(tables[0]):
        if not all(key in t for t in tables):
            continue
        cells = [' → '.join(str(t[key][f]) for t in tables) for f in fields]
        first, last = tables[0][key]['image'], tables[-1][key]['image']
        delta = '%+d (%+.1f%%)' % (last - first, 100.0 * (last - first) / first)
        print('| %s | %s | %s |' % (key, ' | '.join(cells), delta))
    return 0


if __name__ == '__main__':
    sys.exit(main())
