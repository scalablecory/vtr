"""Finds the parts of the patent's circuit that give the measured curves of a ZO2 2.3:
`zo_fit.py [POINTS]`, by default `libraries/media/contour/tests/zo2_measured.inc`.

The circuit is the bass path of Figure 3 of US20090290728A1 (`smartvektor-hardware.md`,
"Deriving Figure 3"): R7, C5 and the bass resistance, then C1, R1, R4 and C3 with R3. The
output capacitor and the treble path are left out, since the curves do not need them. All
curves share one set of parts. The bass resistance alone moves, and it is linear in the step:
R10 + step * 312.5 ohms, a potentiometer of 10 kOhm with 32 equal steps.

It prints the best values, then the set of standard values (E24) near them with the least
error, and for that set the worst error of each step, for the analog circuit and for its
bilinear transform at four sample rates. Curves fix products and ratios of the parts, not the
parts: the 10 kOhm are a choice. New points of the same form need no change here.
"""

import itertools
import pathlib
import re
import sys

import numpy as np
from scipy.optimize import least_squares

ROOT = pathlib.Path(__file__).resolve().parents[3]
POINTS = ROOT / "libraries/media/contour/tests/zo2_measured.inc"
NAMES = ("r1", "r3", "r4", "r7", "r10", "c1", "c3", "c5")
A_STEP = 10000 / 32  # ohms
E24 = (10, 11, 12, 13, 15, 16, 18, 20, 22, 24, 27, 30)
E24 += (33, 36, 39, 43, 47, 51, 56, 62, 68, 75, 82, 91)
RATES = (44100, 48000, 96000, 192000)


def read(path):
    """The points by step: arrays of hertz and decibels, against the step's own 1 kHz."""
    text = pathlib.Path(path).read_text(encoding="utf-8")
    rows = [[float(v) for v in m] for m in re.findall(r"^\{(.+), (.+), (.+)\},$", text, re.M)]
    curves = {}
    for step in sorted({row[0] for row in rows}):
        hz, db = np.array(sorted(row[1:] for row in rows if row[0] == step)).T
        curves[step] = (hz, db - np.interp(3, np.log10(hz), db))
    return curves


def response(parts, step, hz, rate=None):
    """Decibels against 1 kHz, of the circuit or of its bilinear transform at `rate`."""
    r1, r3, r4, r7, r10, c1, c3, c5 = parts
    rb = r10 + step * A_STEP
    first = r7 * c5 + c1 * (rb + r1) + rb * c5
    second = r7 * c5 * c1 * (rb + r1) + rb * c5 * r1 * c1

    def level(f):
        s = 2j * np.pi * f if rate is None else 2j * rate * np.tan(np.pi * f / rate)
        front = second * s**2 / (1 + first * s + second * s**2)
        return 20 * np.log10(abs(front * (1 + s * r3 * c3) / (1 + s * (r3 + r4) * c3)))

    return level(hz) - level(1000.0)


def errors(parts, curves, rate=None):
    return [response(parts, step, hz, rate) - db for step, (hz, db) in curves.items()]


def best(curves):
    """The parts with the least squared error. Each scale that the curves leave open is held
    where the start has it, by a weight too small to matter otherwise."""
    start = np.log([2e4, 1.6e3, 3.6e4, 100, 500, 1.4e-6, 3.3e-7, 6e-7])
    found = []
    for seed in range(12):
        far = start + np.random.default_rng(seed).normal(0, 0.7, len(start))
        found.append(
            least_squares(
                lambda q: np.concatenate([*errors(np.exp(q), curves), 1e-3 * (q - start)]),
                far,
                x_scale="jac",
                max_nfev=400,
            )
        )
    return np.exp(min(found, key=lambda one: one.cost).x)


def near(value, count):
    all_values = np.array([a * 10.0**k for k in range(-13, 6) for a in E24])
    return all_values[np.argsort(abs(np.log(all_values / value)))[:count]]


def standard(parts, curves):
    """E24 values near `parts` with the least squared error. R7 hardly matters: 100 ohms."""
    choice = [near(v, 1 if name == "r7" else 3) for name, v in zip(NAMES, parts, strict=True)]
    choice[NAMES.index("r7")] = np.array([100.0])
    return min(
        itertools.product(*choice),
        key=lambda one: np.sum(np.concatenate(errors(one, curves)) ** 2),
    )


def show(name, parts, curves, rate=None):
    each = errors(parts, curves, rate)
    worst = " ".join(f"{step:g}: {abs(e).max():.2f}" for step, e in zip(curves, each, strict=True))
    print(f"{name:>10}  rms {np.sqrt(np.mean(np.concatenate(each) ** 2)):.3f}, worst of {worst}")


def main():
    curves = read(sys.argv[1] if len(sys.argv) > 1 else POINTS)
    fitted = best(curves)
    chosen = standard(fitted, curves)
    for title, parts in (("best", fitted), ("standard", chosen)):
        print(title, " ".join(f"{n}={v:.3g}" for n, v in zip(NAMES, parts, strict=True)))
    show("best", fitted, curves)
    show("standard", chosen, curves)
    for rate in RATES:
        show(f"{rate} Hz", chosen, curves, rate)


if __name__ == "__main__":
    main()
