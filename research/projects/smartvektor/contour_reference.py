"""What `contour` must do to samples, with 100 digits, for its tests:
`python3 research/projects/smartvektor/contour_reference.py OUT` (OUT is
`libraries/media/contour/tests/contour_reference.hpp`; `--check OUT` compares). It needs
nothing but Python.

It shares with the library only the parts and the meaning of the knobs. The response is put
together from the circuit's impedances, and for the treble from a band that is added, as one
fraction, transformed bilinearly as a whole and run as one long recurrence, where the library
factors it into three sections by hand.
"""

import sys
from decimal import Decimal, getcontext

getcontext().prec = 100
R1, R3, R4, R7, R10 = 20000, 1600, 36000, 100, 510
C1, C3, C5 = Decimal("1.5e-6"), Decimal("330e-9"), Decimal("620e-9")
# The treble's hill: its pitches in hertz, its height in decibels, and its width.
TREBLE_FROM, TREBLE_TO, TREBLE_DB = Decimal(7000), Decimal(17000), Decimal("15.1")
TREBLE_WIDTH, TREBLE_MOST_OF_RATE = Decimal("0.62"), Decimal("0.4")
RATES = (10000.0, 11111.25, 44100.0, 48000.0, 96000.0, 192000.0)
KNOBS = ((0.1, 0.0), (0.6, 0.0), (1.0, 0.0), (0.0, 1.0), (0.05, 0.25), (0.8, 0.5))
FRAMES, KEPT = 6000, 8  # each case keeps its first and its last samples


def sine_and_cosine(x):
    """By their series, for an angle below 1."""
    term, sums = Decimal(1), [Decimal(0), Decimal(0)]
    for n in range(90):
        sums[n % 2] += term if n % 4 < 2 else -term
        term *= x / (n + 1)
    return sums[1], sums[0]


def pi():
    """By Machin's formula."""

    def arc_tangent_of_one_over(n):
        return sum((-1) ** k * Decimal(1) / ((2 * k + 1) * n ** (2 * k + 1)) for k in range(80))

    return 16 * arc_tangent_of_one_over(5) - 4 * arc_tangent_of_one_over(239)


def times(a, b):
    out = [Decimal(0)] * (len(a) + len(b) - 1)
    for i, x in enumerate(a):
        for j, y in enumerate(b):
            out[i + j] += x * y
    return out


def plus(a, b):
    n = max(len(a), len(b))
    return [(a[i] if i < len(a) else 0) + (b[i] if i < len(b) else 0) for i in range(n)]


class Fraction:
    """A quotient of polynomials in s, in ascending powers."""

    def __init__(self, over, under=(1,)):
        self.over, self.under = [Decimal(x) for x in over], [Decimal(x) for x in under]

    def __add__(self, other):
        crossed = plus(times(self.over, other.under), times(other.over, self.under))
        return Fraction(crossed, times(self.under, other.under))

    def __mul__(self, other):
        return Fraction(times(self.over, other.over), times(self.under, other.under))

    def inverse(self):
        return Fraction(self.under, self.over)

    def size(self, pitch):
        """The absolute value at `pitch` radians a second."""

        def squared(ascending):
            parts = [Decimal(0), Decimal(0)]
            for n, a in enumerate(ascending):
                parts[n % 2] += (-1) ** (n // 2) * a * pitch**n
            return parts[0] ** 2 + parts[1] ** 2

        return (squared(self.over) / squared(self.under)).sqrt()


def number(x):
    return Fraction([x])


def beside(a, b):
    return (a.inverse() + b.inverse()).inverse()


def tangent_pitch(hz, rate):
    """The pitch in radians a second that the bilinear transform puts at `hz`."""
    sine, cosine = sine_and_cosine(pi() * hz / rate / 2)  # the half, to stay below 1
    return 2 * rate * 2 * sine * cosine / (cosine**2 - sine**2)


def treble_hill(knob, rate):
    """A band that is added to the plain sound: height - 1 times a band-pass of the second order."""
    pitch = TREBLE_FROM * (TREBLE_TO / TREBLE_FROM) ** knob
    height = Decimal(10) ** (TREBLE_DB * knob / 20)
    top = tangent_pitch(min(pitch, TREBLE_MOST_OF_RATE * rate), rate)
    wide = TREBLE_WIDTH / (2 * pi() * pitch)
    band = Fraction([0, wide], [1, wide, 1 / top**2])
    return number(1) + number(height - 1) * band


def circuit(step):
    """From the input to the amplifier's output, by the impedances, the inversion undone."""
    s = Fraction([0, 1])

    def capacitor(c):
        return (s * number(c)).inverse()

    at_input = number(R1) + capacitor(C1)
    source = number(R7) + capacitor(C5)
    after = beside(number(R10 + step * Decimal(10000) / 32), at_input)
    entered = after * (source + after).inverse()
    back = capacitor(C3) + number(R3)
    feedback = number(1 / Decimal(R4)) + back.inverse()
    return entered * at_input.inverse() * feedback.inverse()


def wanted(rate, bass, treble):
    """The whole response as a fraction, 1 kHz as loud as it was."""
    rate, bass, treble, plain_below = (Decimal(x) for x in (rate, bass, treble, 0.2))
    middle = tangent_pitch(1000, rate)
    whole = number(1)
    if bass:
        whole = circuit(Decimal(32) ** max(bass, plain_below))
        if bass < plain_below:
            wet = bass / plain_below
            whole = whole * number(wet / whole.size(middle)) + number(1 - wet)
    if treble:
        whole = whole * treble_hill(treble, rate)
    return whole * number(1 / whole.size(middle))


def trimmed(ascending):
    """Without powers whose factor is 0."""
    while len(ascending) > 1 and ascending[-1] == 0:
        ascending = ascending[:-1]
    return ascending


def recurrence(whole, rate):
    """The bilinear transform's coefficients in ascending powers of 1/z, without the common
    factors of s, whose poles at z = 1 would let rounding errors grow."""
    over, under = trimmed(whole.over), trimmed(whole.under)
    while over[0] == 0 and under[0] == 0:
        over, under = over[1:], under[1:]
    order = max(len(over), len(under)) - 1
    k = 2 * Decimal(rate)

    def transformed(ascending):
        out = [Decimal(0)]
        for power, value in enumerate(ascending):
            term = [value * k**power]
            for _ in range(power):
                term = times(term, [1, -1])
            for _ in range(order - power):
                term = times(term, [1, 1])
            out = plus(out, term)
        return out

    over, under = transformed(over), transformed(under)
    return [x / under[0] for x in over], [x / under[0] for x in under]


def sample(i):
    """1, and then steps of 1/256 in a mixed order, as the C++ tests make them."""
    return Decimal(1) if i == 0 else Decimal((i * 73 + 19) % 257 - 128) / 256


def run(over, under):
    order = len(over) - 1
    kept, out = [Decimal(0)] * (order + 1), []
    for i in range(FRAMES):
        x = sample(i)
        y = over[0] * x + kept[0]
        for j in range(order):
            kept[j] = over[j + 1] * x - under[j + 1] * y + kept[j + 1]
        out.append(y)
    return out[:KEPT] + out[-KEPT:]


def text():
    lines = [
        "// Generated by research/projects/smartvektor/contour_reference.py with 100 digits: what",
        "// contour must do to samples. Do not edit.",
        "// clang-format off",
        "#pragma once",
        "#include <array>",
        "",
        "namespace contour_reference {",
        "// The first and the last samples of `frames` that come out for one rate and setting.",
        "struct run {",
        "  double rate, bass, treble;",
        f"  std::array<double, {KEPT}> first, last;",
        "};",
        f"inline constexpr int frames = {FRAMES};",
        f"inline constexpr std::array<run, {len(RATES) * len(KNOBS)}> runs{{{{",
    ]
    for rate in RATES:
        for bass, treble in KNOBS:
            values = [float(v).hex() for v in run(*recurrence(wanted(rate, bass, treble), rate))]
            lines.append(f"{{{rate!r}, {bass!r}, {treble!r},")
            for part, end in ((values[:KEPT], ","), (values[KEPT:], "},")):
                lines.append(" {" + ", ".join(part[:4]) + ",")
                lines.append("  " + ", ".join(part[4:]) + "}" + end)
    return "\n".join([*lines, "}};", "} // namespace contour_reference", ""])


def main():
    if sys.argv[1] == "--check":
        with open(sys.argv[2], encoding="utf-8") as file:
            sys.exit(0 if file.read() == text() else "the committed file is another one")
    with open(sys.argv[1], "w", encoding="utf-8") as file:
        file.write(text())


if __name__ == "__main__":
    main()
