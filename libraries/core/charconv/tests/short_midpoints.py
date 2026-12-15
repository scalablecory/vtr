#!/usr/bin/env python3
"""Lists pairs of adjacent doubles whose midpoint is a short decimal (d * 10^n, d of at
most four digits, n from 15 to 39): the cases where format_double's inclusive and
exclusive interval ends decide the text. charconv_test's "a double whose rounding
interval ends on a short decimal is written shortest" takes its pairs from here."""
import collections
import importlib.util
import pathlib
from fractions import Fraction

spec = importlib.util.spec_from_file_location(
    "exact_oracle", pathlib.Path(__file__).with_name("exact_oracle.py"))
oracle = importlib.util.module_from_spec(spec)
spec.loader.exec_module(oracle)

per_exponent = collections.defaultdict(list)
for n in range(15, 40):
    for d in range(1, 10000):
        if d % 10 == 0:
            continue
        v = d * Fraction(10) ** n
        b = oracle.exact_bits(v)
        if b is None or oracle.bits_value(b) == v:
            continue
        x = oracle.bits_value(b)
        other = b + 1 if x < v else b - 1
        if (x + oracle.bits_value(other)) / 2 == v:
            per_exponent[n].append((d, min(b, other)))
for n in sorted(per_exponent):
    print(n, len(per_exponent[n]),
          ["%de%d lower 0x%016x" % (d, n, lower) for d, lower in per_exponent[n][:3]])
print(sum(len(v) for v in per_exponent.values()), "pairs")
