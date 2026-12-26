"""What was measured of a ZO2, for the page of Contour: read from the points that Contour's own
test compares its curves with, so that the picture shows the same ones."""
import math
import re

from tree import Stale, read

POINTS = 'libraries/media/contour/tests/zo2_measured.inc'
# Those of the unit's settings that Contour's knob has: at 1, the lowest, the unit still does a
# little, and Contour nothing.
STEPS = (2, 4, 8, 16, 32)


def at_1000(points):
    """The level at 1,000 Hz, on a straight line between the two points around it."""
    for (low, under), (high, over) in zip(points, points[1:]):
        if low < 1000 <= high:
            return under + (over - under) * math.log(1000 / low) / math.log(high / low)
    raise Stale('%s has a step without points around 1,000 Hz' % POINTS)


def curves(text):
    """{step: [(Hz, dB)]}, each step against its own 1,000 Hz: only that has a meaning."""
    found = {}
    for step, hz, db in re.findall(r'^\{(\d+), ([\d.e+]+), ([-\d.]+)\},$', text, re.M):
        found.setdefault(int(step), []).append((float(hz), float(db)))
    if not set(STEPS) <= set(found) or any(len(found[step]) < 40 for step in STEPS):
        raise Stale('%s lacks points of the steps %s' % (POINTS, ', '.join(map(str, STEPS))))
    return {step: [(hz, db - at_1000(found[step])) for hz, db in found[step]] for step in STEPS}


def script():
    """The page's measured.js."""
    rows = ['  %d: [%s],' % (step, ', '.join('[%g, %.3f]' % point for point in points))
            for step, points in curves(read(POINTS)).items()]
    return ('// How much louder a ZO2 made each pitch than 1,000 Hz, by the setting of its bass '
            'knob: [Hz, dB].\n// Made by measured.py from %s.\n'
            'export const measured = {\n%s\n};\n' % (POINTS, '\n'.join(rows)))
