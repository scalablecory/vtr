#!/usr/bin/env python3
"""Searches for a double where format_double's rule `upper_delta == 1 && (m != 9 || u != 0)`
differs from `(m != 9)`: a transcription of round_shortest over exact decimals, run both
ways on odd significands from 2^54 to 2^75 (where midpoints are integers of 17 to 23
digits, so the upper end can stop at the deciding digit). None is expected: the case needs
an interval wider above than below, which only a power of two has, and its significand
is even (the mutation spec keeps the mutant as a survivor for this reason)."""
import random
from fractions import Fraction
from math import gcd


def decimal_digits(fr):
    """(digits, dp): fr = 0.d1d2... * 10^dp exactly (fr > 0 with a finite expansion)."""
    num, den = fr.numerator, fr.denominator
    k = 0
    while den != 1:
        num *= 10
        k += 1
        g = gcd(num, den)
        num //= g
        den //= g
    s = str(num)
    return [int(c) for c in s.rstrip("0")], len(s) - k


def decision(mant, exp, mutant):
    d, ddp = decimal_digits(mant * Fraction(2) ** (exp - 52))
    up, udp = decimal_digits((2 * mant + 1) * Fraction(2) ** (exp - 53))
    ml, el = (mant - 1, exp) if mant > 1 << 52 or exp == -1022 else (mant * 2 - 1, exp - 1)
    lo, ldp = decimal_digits((2 * ml + 1) * Fraction(2) ** (el - 53))
    inclusive = mant % 2 == 0
    delta = 0
    ui = 0
    while True:
        mi = ui - udp + ddp
        if mi >= len(d):
            return "whole"
        li = ui - udp + ldp
        lower_digit = lo[li] if 0 <= li < len(lo) else 0
        m = d[mi] if mi >= 0 else 0
        u = up[ui] if ui < len(up) else 0
        ok_down = lower_digit != m or (inclusive and li + 1 == len(lo))
        if delta == 0 and m + 1 < u:
            delta = 2
        elif delta == 0 and m != u:
            delta = 1
        elif delta == 1 and ((m != 9) if mutant else (m != 9 or u != 0)):
            delta = 2
        ok_up = delta > 0 and (inclusive or delta > 1 or ui + 1 < len(up))
        if ok_down or ok_up:
            return (mi + 1, ok_down, ok_up)
        ui += 1


rng = random.Random(7)
differences = 0
for _ in range(300000):
    exp = rng.randint(54, 75)
    mant = (1 << 52) | rng.getrandbits(52) | 1
    if decision(mant, exp, False) != decision(mant, exp, True):
        differences += 1
        print("differs: bits %016x" % (((exp + 1023) << 52) | (mant - (1 << 52))))
print("tried 300000, differences", differences)
