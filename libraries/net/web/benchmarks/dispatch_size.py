#!/usr/bin/env python3
"""Code size of web_bench's generated and bare hand-written dispatchers, everything but the
handlers they share (the wrapper with the router's duties, namespace `fair`, counts for
neither).

    libraries/net/web/benchmarks/dispatch_size.py BINARY

Sums `nm -C -S` sizes of the text symbols of each side: the generated router (the
router's, matcher's and binding functions of vtr::web) and the hand-written dispatcher
(namespace `hand`). The helpers both call (write_text, write_status, match_accepts,
media_type_of, equals_lower, host_without_port) and the handlers count for neither. Prints
one line per side and their ratio.
"""
import re
import subprocess
import sys

GENERATED = re.compile(r'vtr::web::(router<|detail::(matcher<|chooser<|invoke<|bind_|decode_text|'
                       r'convert<|write_result<|write_value<|match_state<|long_segment_end|'
                       r'unreserved_escape|decode_unreserved|holds_percent))')
HAND = re.compile(r'^hand::')


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = subprocess.run(['nm', '-C', '-S', '--size-sort', sys.argv[1]], capture_output=True,
                         text=True, check=True).stdout
    sizes = {'generated': [0, 0], 'hand-written': [0, 0]}
    for line in out.splitlines():
        parts = line.split(None, 3)
        if len(parts) < 4 or parts[2] not in 'tTwW':
            continue
        size, name = int(parts[1], 16), parts[3]
        side = ('generated' if GENERATED.search(name) else
                'hand-written' if HAND.search(name) else None)
        if side:
            sizes[side][0] += size
            sizes[side][1] += 1
    for side, (size, count) in sizes.items():
        print('%-12s %7d B in %d functions' % (side, size, count))
    if sizes['hand-written'][0]:
        print('ratio        %.2f' % (sizes['generated'][0] / sizes['hand-written'][0]))


if __name__ == '__main__':
    main()
