#!/usr/bin/env python3
"""Runs estimation_first (the command given) on the first hours of a tank's gauge and on all of
them, and on readings that say nothing."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, show  # noqa: E402

# A tank with 800 litres that loses 9 in an hour, read by a gauge that is off by about 10.
LITRES = (803, 781, 789, 770, 757, 771, 735, 741, 727, 713, 721, 699,
          678, 694, 668, 657, 665, 641, 643, 620, 631, 607, 598, 604)

with folder():
    pathlib.Path('litres.txt').write_text(''.join('%d\n' % x for x in LITRES), encoding='utf-8')
    if show('head -n 6 litres.txt | ./estimation_first 10') != 0:
        sys.exit(1)
    if show('./estimation_first 10 < litres.txt') != 0:
        sys.exit(1)
    for wrong in ('echo 803 781 none 770', 'echo 604 598 607 631', 'echo 803',
                  'echo 800 700 600 500 800 700 600', "printf '803 781 770 -'"):
        if show(wrong + ' | ./estimation_first 10') == 0:
            sys.exit('it did not refuse')
    if show('./estimation_first 1,5 < litres.txt') == 0:
        sys.exit('it took 1,5 for a number')
