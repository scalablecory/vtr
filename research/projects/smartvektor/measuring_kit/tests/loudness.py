#!/usr/bin/env python3
"""Are the forms of the song in a page equally loud at 1 kHz, both sides together, and do they lean
to one side as the device does? Computed from the page alone, by another way than the kit's
(Welch's), as the second trial's author did it.

    loudness.py PAGE.html [LEAN]    exit 0 when every form is within 0.1 dB of the plain one, and
                                    the first, the device's, leans LEAN dB to the left (usual: 0)
"""
import base64
import pathlib
import re
import sys

import numpy

RATE, WINDOW = 48000, 16384


def forms(page):
    """The name and the samples of each form."""
    pattern = r"class=version [^>]*data-name='([^']*)'>([^<]*)</script>"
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


def wrong(page, lean):
    """What is not as it must be, in words."""
    found = dict(forms(page))
    if len(found) < 3:
        return ['only %d forms' % len(found)]
    plain = [power(side) for side in found.pop('Plain').T]
    out = []
    for i, (name, sound) in enumerate(found.items()):
        its = [power(side) for side in sound.T]
        by = 10 * numpy.log10(sum(its) / sum(plain))
        leans = 10 * numpy.log10(its[0] / plain[0] / (its[1] / plain[1]))
        if abs(by) > 0.1:
            out.append('%s: %+.2f dB at 1 kHz' % (name, by))
        if abs(leans - (lean if i == 0 else 0)) > 0.1:
            out.append('%s leans to the left by %.2f dB' % (name, leans))
    return out


def main():
    lean = float(sys.argv[2]) if len(sys.argv) > 2 else 0
    failed = wrong(pathlib.Path(sys.argv[1]).read_text(encoding='utf-8'), lean)
    for each in failed:
        print('[FAIL] %s' % each)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
