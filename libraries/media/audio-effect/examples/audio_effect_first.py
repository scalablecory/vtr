#!/usr/bin/env python3
"""Runs audio_effect_first (the command given) on a soft song with the knob at three places, and
measures a deep and a high pitch in what it wrote; then on what it has to refuse."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, level, show, show_refused, tone, write  # noqa: E402

with folder():
    write('song.wav', 48000, 2, lambda t: (0.02 * tone(t, 50) + 0.02 * tone(t, 2000),) * 2)
    for bass in '0', '6', '12':
        if show('./audio_effect_first song.wav warm.wav ' + bass) != 0:
            sys.exit(1)
        print('  bass %5.1f dB, voice %5.1f dB' % (level('warm.wav', 50), level('warm.wav', 2000)))
    show_refused('./audio_effect_first song.wav ./song.wav 6', 'song.wav')
    show('./audio_effect_first song.wav warm.wav more')
    write('cinema.wav', 48000, 0.1, lambda t: (0.02 * tone(t, 50),) * 16)
    show('./audio_effect_first cinema.wav warm.wav 6')
