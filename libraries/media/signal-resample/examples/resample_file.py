#!/usr/bin/env python3
"""Runs resample_file (the command given) on a song of three pitches, up and down, and
measures them before and after; then on what it has to refuse."""
import contextlib
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, level, show, show_refused, tone, write  # noqa: E402


def song(t):
    """Three pitches on the left, the highest one near the top of hearing; the lowest one
    alone on the right."""
    return 0.3 * tone(t, 440) + 0.2 * tone(t, 5000) + 0.1 * tone(t, 13000), 0.3 * tone(t, 440)


def shown(name, hz):
    """The level of a pitch in a file."""
    db = level(name, hz)
    return '%6.1f dB' % db if db > -80 else 'below -80'


with folder():
    write('song.wav', 44100, 2, song)
    if show('./resample_file song.wav card.wav 48000') != 0 or \
            show('./resample_file song.wav speech.wav 16000') != 0:
        sys.exit(1)
    print('           song.wav   card.wav   speech.wav')
    for hz in (440, 5000, 13000):
        speech = shown('speech.wav', hz) if hz < 8000 else 'no room for it'
        print('%5d Hz  %s  %s  %s' % (hz, shown('song.wav', hz), shown('card.wav', hz), speech))
    # Where 13000 Hz would come out, if samples were left out and nothing else done.
    print(' 3000 Hz  %s  %s  %s' % tuple(shown(name, 3000) for name in (
        'song.wav', 'card.wav', 'speech.wav')))
    show_refused('./resample_file song.wav ./song.wav 48000', 'song.wav')
    show('./resample_file song.wav new.wav 48')
    show('./resample_file sogn.wav new.wav 48000')
    write('loud.wav', 44100, 0.1, lambda t: (9 * tone(t, 440),))  # distorted: up to full scale
    show('./resample_file loud.wav new.wav 48000')
    # Without a word unless it goes wrong: a stopped recording is a song.wav.part, and a file
    # song.wav is written there first.
    pathlib.Path('song.wav').rename('song.wav.part')
    with contextlib.redirect_stdout(None):
        show_refused('./resample_file song.wav.part song.wav 48000', 'song.wav.part')
        show_refused('./resample_file song.wav.part new2.wav 48000x', 'song.wav.part')
