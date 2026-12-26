#!/usr/bin/env python3
"""Runs filter_hum (the command given) on a recording with a hum in it, and measures some
pitches before and after; then on what it has to refuse."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, level, show, show_refused, tone, write  # noqa: E402


def talk(t):
    """Left a voice of three pitches that says a syllable three times a second, right nothing;
    the hum of a bad cable in both."""
    hum = 0.05 * tone(t, 50) + 0.03 * tone(t, 100) + 0.05 * tone(t, 150) + 0.01 * tone(t, 200)
    voice = 0.2 * tone(t, 230) + 0.15 * tone(t, 460) + 0.05 * tone(t, 1840)
    return hum + voice * (1 + tone(t, 3)) / 2, hum


with folder():
    write('talk.wav', 16000, 3, talk)
    if show('./filter_hum talk.wav clean.wav 50') != 0:
        sys.exit(1)
    print('           talk.wav   clean.wav')
    for hz, what in ((50, 'hum'), (100, 'hum'), (150, 'hum'), (200, 'hum'), (230, 'voice'),
                     (460, 'voice'), (1840, 'voice')):
        before, after = level('talk.wav', hz), level('clean.wav', hz)
        after = '%6.1f dB' % after if after > -70 else 'below -70'
        print('%5d Hz %6.1f dB   %s  %s' % (hz, before, after, what))
    show_refused('./filter_hum talk.wav ./talk.wav 50', 'talk.wav')
    show('./filter_hum talk.wav clean.wav fifty')
    show('./filter_hum tlak.wav clean.wav 50')
    pathlib.Path('half.wav').write_bytes(pathlib.Path('talk.wav').read_bytes()[:96044])
    show('./filter_hum half.wav clean.wav 50')
