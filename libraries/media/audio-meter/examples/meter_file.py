#!/usr/bin/env python3
"""Runs meter_file (the command given) on recordings whose numbers are known."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, show, tone, write  # noqa: E402


def talk(t):
    """A quiet voice on the left; on the right a cable that brings a quarter of it, and a
    direct current."""
    voice = 0.1 * tone(t, 1000) * (1 + tone(t, 2)) / 2
    return voice, voice / 4 + 0.12


with folder():
    write('talk.wav', 48000, 4, talk)
    if show('./meter_file talk.wav') != 0:
        sys.exit(1)
    # A sine of 1000 Hz at full scale in both channels is 0 LUFS, and in one alone -3.
    write('sine.wav', 48000, 2, lambda t: (tone(t, 1000),))
    show('./meter_file sine.wav')
    write('click.wav', 48000, 0.1, lambda t: (0.02 + 0.5 * tone(t, 1000),))
    show('./meter_file click.wav')
    write('film.wav', 48000, 0.1, lambda t: (0,) * 6)
    show('./meter_file film.wav')
    pathlib.Path('half.wav').write_bytes(pathlib.Path('sine.wav').read_bytes()[:96044])
    show('./meter_file half.wav')
