#!/usr/bin/env python3
"""Runs envelope_first (the command given) on two blows of a drum, the second one softer and on
the right alone."""
import math
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, show, tone, write  # noqa: E402


def drum(t):
    first = 0.9 * math.exp(-(t - 0.1) / 0.03) * tone(t, 180) if t >= 0.1 else 0
    second = 0.5 * math.exp(-(t - 0.5) / 0.03) * tone(t, 180) if t >= 0.5 else 0
    return first, first + second


with folder():
    write('drum.wav', 44100, 0.8, drum)
    if show('./envelope_first drum.wav') != 0:
        sys.exit(1)
