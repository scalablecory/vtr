#!/usr/bin/env python3
"""Code size of the two dispatchers in a built route_trie_probe (research/web-minimal-api.md).

    python3 research/web-minimal-api/dispatch_size.py build/probe/route_trie_probe

Sums the text symbols (nm -C -S) of each side: `run_generated` and every `gen::router`
function, against `run_by_hand` and every `hand::` function. The handlers and the shared
helpers (`gen::ieq`, `gen::convert`, ...) are counted on neither side, whichever inlines
them.
"""
import subprocess
import sys


def main():
    out = subprocess.run(['nm', '-C', '-S', sys.argv[1]], capture_output=True, text=True,
                         check=True).stdout
    sides = {'generated': [0, 0], 'by hand': [0, 0]}
    for line in out.splitlines():
        parts = line.split(None, 3)
        if len(parts) != 4 or parts[2] not in 'tTwW':
            continue
        size, name = int(parts[1], 16), parts[3]
        # nm cannot demangle GCC's names for string-literal template arguments: match the
        # mangled prefixes too.
        if (name.startswith('run_generated') or 'gen::router<' in name
                or '_ZN3gen6router' in name or '_Z13run_generated' in name):
            side = 'generated'
        elif (name.startswith('run_by_hand') or '::hand::' in name
              or '_ZN12_GLOBAL__N_14hand' in name or '_Z11run_by_hand' in name):
            side = 'by hand'
        else:
            continue
        sides[side][0] += size
        sides[side][1] += 1
    for side, (size, count) in sides.items():
        print(f'{side}: {size} bytes in {count} functions')


if __name__ == '__main__':
    main()
