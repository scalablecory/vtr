#!/usr/bin/env python3
"""Runs wav_fade (the command given) on a steady tone and looks at its last second; then on the
recording by another name and as the `.part` that a stopped recording leaves, which it refuses."""
import contextlib
import os
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import COMMAND, folder, read, show, show_refused, write  # noqa: E402

RATE = 8000


def check(good, what):
    if not good:
        sys.exit(what)


with folder():
    write('song.wav', RATE, 3, lambda t: (0.5, -0.25))  # stereo, and the same all the time
    before = pathlib.Path('song.wav').read_bytes()
    check(show('./wav_fade song.wav faded.wav') == 0, 'it failed')
    check(pathlib.Path('song.wav').read_bytes() == before, 'the recording changed')
    faded = pathlib.Path('faded.wav').read_bytes()[-3 * RATE * 2 * 4:]
    left = struct.unpack('<%df' % (3 * RATE * 2), faded)[::2]
    loud = read('song.wav')[1][0]
    check(all(x == loud for x in left[:2 * RATE]), 'the first two seconds changed')
    check(abs(left[2 * RATE + RATE // 2] - loud / 2) < 0.001 and abs(left[-1]) < 0.001,
          'the last second does not fade')
    show_refused('./wav_fade song.wav ./song.wav', 'song.wav')
    # Without a word unless it goes wrong.
    with contextlib.redirect_stdout(None):
        write('short.wav', RATE, 0.5, lambda t: (0.5,))
        check(show('./wav_fade short.wav faded.wav') == 0, 'a short song failed')
        pathlib.Path('song.wav').rename('song.wav.part')
        show_refused('./wav_fade song.wav.part song.wav', 'song.wav.part')
        if os.path.exists('/dev/full') and not COMMAND[0].endswith('.exe'):
            check(show('./wav_fade short.wav faded.wav > /dev/full') == 1, 'lost output')
