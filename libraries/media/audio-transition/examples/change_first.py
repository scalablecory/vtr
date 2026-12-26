#!/usr/bin/env python3
"""Runs change_first (the command given) on a song with a bright tone in it, and looks for a
click in what it wrote: the largest step from one sample to the next, beside the step that is
there when the bright sound is put behind the dark one without a fade."""
import pathlib
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, read, show, show_refused, tone, write  # noqa: E402

RATE = 48000


def song(t):
    """Both tones are the same again after each second. The bright one is at its highest when
    the button is pressed: a jump is worst there."""
    return (0.2 * tone(t, 100) + 0.08 * tone(t + 1 / 12000, 3000),) * 2


def step(samples):
    return max(abs(b - a) for a, b in zip(samples, samples[1:]))


with folder():
    write('song.wav', RATE, 4, song)
    if show('./change_first song.wav changed.wav') != 0:
        sys.exit(1)
    _, heard = read('changed.wav')
    dark, bright = heard[RATE:2 * RATE], heard[3 * RATE:]
    print('largest step from one sample to the next')
    print('  while dark, while bright  %.3f, %.3f' % (step(dark), step(bright)))
    print('  during the change         %.3f' % step(heard[2 * RATE - 480:2 * RATE + 4800]))
    print('  changed at once           %.3f' % step([dark[-1], bright[0]]))
    show_refused('./change_first song.wav ./song.wav', 'song.wav')
    write('voice.wav', RATE, 0.1, lambda t: (0.2 * tone(t, 200),))
    show('./change_first voice.wav changed.wav')
    # Without a word unless it goes wrong: what a recording that broke off leaves behind, saved
    # under the name that the recording was to have. `save` would write over it.
    part = pathlib.Path('take.wav.part')
    part.write_bytes(pathlib.Path('song.wav').read_bytes())
    if subprocess.run([*sys.argv[1:], part, 'take.wav'], stdout=subprocess.DEVNULL,
                      check=False).returncode == 0 or not part.exists():
        sys.exit('it destroyed the recording that it read')
