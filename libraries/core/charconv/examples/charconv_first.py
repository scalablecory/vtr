#!/usr/bin/env python3
"""Runs charconv_first (the command given) on good numbers, and on what people type instead."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, show  # noqa: E402

if show('./charconv_first 12.50 7 .25') != 0:
    sys.exit(1)
with folder():
    if show("./charconv_first 12.50 7 .25 3,20 12x '' 1e999 > sum.txt") == 0:
        sys.exit('it did not say that it left something out')
    show('cat sum.txt')
if show('./charconv_first 1e308 1e308') == 0:
    sys.exit('it took infinity for a sum')
