#!/usr/bin/env python3
"""Are the forms of the song in a page equally loud at 1 kHz? Computed from the page alone, by
another way than the kit's (Welch's), as the second trial's author did it.

    loudness.py PAGE.html...        exit 0 when every form is within 0.1 dB of the plain one
"""
import base64
import pathlib
import re
import sys

import numpy

RATE, WINDOW = 48000, 16384


def forms(page):
    """The name and the samples of each form."""
    pattern = r"class=version data-name='([^']*)'>([^<]*)</script>"
    for name, letters in re.findall(pattern, page):
        raw = numpy.frombuffer(base64.b64decode(letters), dtype='<i2')
        yield name, raw.reshape(-1, 2) / 32768


def power(sound):
    """Of 900 to 1120 Hz, in the mean of overlapping windows."""
    shape = numpy.hanning(WINDOW)
    hz = numpy.fft.rfftfreq(WINDOW, 1 / RATE)
    inside = (hz > 900) & (hz < 1120)
    return sum((numpy.abs(numpy.fft.rfft(shape * sound[at:at + WINDOW]))[inside] ** 2).sum()
               for at in range(0, len(sound) - WINDOW, WINDOW // 2))


def wrong(page):
    """What is not equally loud, in words."""
    found = dict(forms(page))
    if len(found) < 3:
        return ['only %d forms' % len(found)]
    plain = found.pop('Plain')
    out = []
    for name, sound in found.items():
        for side in (0, 1):
            by = 10 * numpy.log10(power(sound[:, side]) / power(plain[:, side]))
            if abs(by) > 0.1:
                out.append('%s, channel %d: %+.2f dB at 1 kHz' % (name, side, by))
    return out


def main():
    failed = 0
    for path in sys.argv[1:]:
        for each in wrong(pathlib.Path(path).read_text(encoding='utf-8')):
            print('[FAIL] %s: %s' % (path, each))
            failed += 1
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
