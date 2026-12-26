#!/usr/bin/env python3
"""Runs band_first (the command given) on a song whose D booms, and on one whose D does not,
and measures three pitches before and after; then on what it has to refuse."""
import contextlib
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, level, show, show_refused, tone, write  # noqa: E402


def song(bass):
    """A bass that holds its D, a guitar and a voice; the bass alone on the right."""
    def sound(t):
        d = bass * tone(t, 73)
        return d + 0.1 * tone(t, 330) + 0.1 * tone(t, 880), d
    return sound


with folder():
    for name, bass in ('song.wav', 0.6), ('soft.wav', 0.05):
        write(name, 48000, 3, song(bass))
        if show('./band_first %s better.wav 73' % name) != 0:
            sys.exit(1)
        print('         %s   better.wav' % name)
        for hz, what in ((73, 'bass'), (330, 'guitar'), (880, 'voice')):
            print('%4d Hz %6.1f dB   %6.1f dB   %s' % (hz, level(name, hz),
                                                       level('better.wav', hz), what))
    show_refused('./band_first song.wav ./song.wav 73', 'song.wav')
    show('./band_first song.wav better.wav D')
    # Without a word unless it goes wrong: a stopped recording is a song.wav.part, and a file
    # song.wav is written there first.
    pathlib.Path('song.wav').rename('song.wav.part')
    with contextlib.redirect_stdout(None):
        show_refused('./band_first song.wav.part song.wav 73', 'song.wav.part')
        show_refused('./band_first song.wav.part new.wav 73,5', 'song.wav.part')
