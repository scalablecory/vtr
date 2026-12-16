#!/usr/bin/env python3
"""Prints texts that make to_double read twice (the 800-digit second attempt) at the ends
of the range, one per line, for timing: for each of four midpoints (the least
subnormal's, the largest subnormal's upper one, the least normal's, the largest
double's), its first 799 digits less one unit (the first attempt sees "a 4 and nines")
and its first 60 digits padded past 3000 with a final 1."""
import importlib.util
import pathlib
from fractions import Fraction

_MODULE = pathlib.Path(__file__).resolve().parents[4] / "tools" / "reference" / "exact_double.py"
_SPEC = importlib.util.spec_from_file_location("exact_double", _MODULE)
exact = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(exact)
digits_of = exact.leading_digits


def text(digits, e):
    return digits[0] + "." + digits[1:] + "e" + str(e)


midpoints = [
    Fraction(1, 2**1075),
    (2 * (2**52 - 1) + 1) * Fraction(1, 2**1075),
    (2 * 2**52 + 1) * Fraction(1, 2**1075),
    (2 * (2**53 - 1) + 1) * Fraction(2) ** 970,
]
for mid in midpoints:
    d, e = digits_of(mid, 800)
    d = d.rstrip("0")
    under = str(int(d[:799]) - 1) if len(d) >= 799 else d + "0" * (799 - len(d))
    print(text(under, e))
    print(text(d[:60] + "0" * 3000 + "1", e))
