"""Reads the curves of a ZO2 2.3 off the two graphs of the owner's review and writes them as
data: `zo_trace.py fr_low.png fr_high.png OUT`.

The graphs are https://int64.org/2012/01/27/the-digizoid-zo/fr_low.png and fr_high.png. They
are not in the repository. The output has one row a point, `{step, hz, db},`, which C++ can
include and `zo_fit.py` reads. A better measurement replaces that file; this program is needed
only for the graphs.

A row is the unit against the sound card alone (the graph's white curve), which RMAA drew in
the same picture. RMAA set the levels of the curves, so only differences within one step mean
something.
"""

import sys

import numpy as np
from PIL import Image

# Rows of the grid lines: the highest and the lowest labelled level, in dB.
LEVELS = {"low": ((29, 4), (262, -4)), "high": ((28, 12), (246, -3))}
STEPS = {"low": (1, 2, 4), "high": (8, 16, 32)}
COLORS = ((0, 255, 0), (0, 255, 255), (255, 0, 255))
LOOP = (255, 255, 255)
# The columns 66, 228, 390 and 552 are 10, 100, 1000 and 10000 Hz.
DECADE, TEN_HZ = 162, 66
# RMAA joins its points by straight lines. Below 20 Hz they are far apart, so only the point at
# 15 Hz is read there; from 20 Hz on the lines are shorter than the curve's bend.
FIRST, SMOOTH, LAST = 95, 115, 602
# How far the drawn line may be from where the last columns lead, in rows.
NEAR = 3.0

HEADER = """\
// A ZO2 2.3 at six of its 32 steps: {step, hz, db}, the unit against the sound card alone.
// Read off the graphs of https://int64.org/2012/01/27/the-digizoid-zo/ (RMAA, 24-bit, 48 kHz,
// Xonar D2 loopback, 75 ohm) by research/projects/smartvektor/zo_trace.py. The level of a
// whole step means nothing.
"""


def hertz(x):
    return 10 ** (1 + (x - TEN_HZ) / DECADE)


def ink(image, color):
    """How much of `color` each pixel has, from 0 to 1, and how much of another curve's."""
    r, g, b = (image[:, :, i] / 255 for i in range(3))
    gray = np.minimum(np.minimum(r, g), b)
    of = {
        (0, 255, 0): g - np.maximum(r, b),
        (0, 255, 255): np.minimum(g, b) - r,
        (255, 0, 255): np.minimum(r, b) - g,
        LOOP: np.where(gray > 0.45, gray, 0),  # the grid is darker
    }
    own = np.maximum(of[color], 0)
    return own, sum(np.maximum(v, 0) for k, v in of.items() if k != color)


def rows_of(image, color):
    """The row of the curve in each column, to a part of a pixel: the center of its ink. From
    the right end, where nothing else is drawn, to the left. The legend has the curves' colors,
    so ink counts only where the last columns lead to, and not where another curve touches."""
    own, other = ink(image, color)
    seen, touched = {}, set()
    for x in range(LAST, 40, -1):
        rows = np.flatnonzero(own[:264, x] > 0.1)
        if not seen:
            rows = rows[rows > 70]  # below the legend
        runs = [r for r in np.split(rows, np.flatnonzero(np.diff(rows) > 1) + 1) if len(r)]
        found = [(float(np.average(r, weights=own[r, x])), r) for r in runs if len(r) < 7]
        if not found:
            continue
        want = found[-1][0]
        if seen:
            near = sorted(seen)[:24]
            bend = 2 if len(near) == 24 else 0
            want = np.polyval(np.polyfit(np.array(near) - x, [seen[q] for q in near], bend), 0)
        row, run = min(found, key=lambda one, want=want: abs(one[0] - want))
        if abs(row - want) > NEAR:
            continue
        seen[x] = row
        if other[max(run[0] - 1, 0) : run[-1] + 2, x].max() > 0.1:
            touched.add(x)
    return {x: row for x, row in seen.items() if x not in touched}


def main():
    low, high, out = sys.argv[1:]
    rows = []
    for name, path in (("low", low), ("high", high)):
        image = np.array(Image.open(path).convert("RGB")).astype(int)
        (top, most), (bottom, least) = LEVELS[name]
        scale = (most - least) / (bottom - top)
        loop = rows_of(image, LOOP)
        columns = sorted(loop)
        for step, color in zip(STEPS[name], COLORS, strict=True):
            curve = rows_of(image, color)
            for want in (FIRST, *range(SMOOTH, LAST, 6)):
                # The nearest column where the curve is not covered by another one.
                x = min(curve, key=lambda q, want=want: abs(q - want))
                if abs(x - want) > 2:
                    continue
                alone = np.interp(x, columns, [loop[q] for q in columns])
                rows.append(f"{{{step}, {hertz(x):.4g}, {(alone - curve[x]) * scale:.3f}}},")
    with open(out, "w", encoding="utf-8") as file:
        file.write(HEADER + "\n".join(rows) + "\n")
    print(len(rows), "points")


if __name__ == "__main__":
    main()
