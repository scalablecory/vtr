#!/usr/bin/env python3
"""Writes `charconv_values.cpp`'s cases, each answer from exact rational arithmetic
(`tools/reference/exact_double.py`), never from the build machine's double functions:

    charconv_cases.py OUT.inc

- reads: midpoints between adjacent doubles at fixed binary exponents (subnormal, the
  least normal, mid-range, the largest), as the exact tie, cut to 17, 40 and 60 digits,
  one unit over, and a few past 800 digits; short texts on the fast path; the overflow
  tie and underflow. Each with the bits to_double must return, or its refusal.
- writes: the doubles at those exponents and their neighbours, powers of two and seeded
  random bits, each with the text format_double must write (shortest digits, nearest,
  laid out as std::to_chars writes: fixed or scientific, whichever is shorter, fixed on a
  tie; a whole number in fixed form carries its exact digits).
- fixed: format_fixed's text for a few fraction-digit counts, half to even on the exact
  value.

The build runs it (CMakeLists.txt at the root); `exact_oracle.py` checks the same
conversions on the host at a larger sample.
"""
import importlib.util
import pathlib
import random
import sys
from fractions import Fraction

_MODULE = pathlib.Path(__file__).resolve().parents[2] / "tools" / "reference" / "exact_double.py"
_SPEC = importlib.util.spec_from_file_location("exact_double", _MODULE)
exact = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(exact)

EXPONENTS = (0, 1, 2, 3, 30, 300, 700, 1000, 1022, 1023, 1024, 1075, 1076, 1100, 1400, 1800,
             2000, 2045, 2046)
EDGE_BITS = (0x0007FFFFFFFFFFFF, 0x0008000000000000, 0x000FFFFFFFFFFFFE, 0x000FFFFFFFFFFFFF,
             0x0010000000000000)


def text_of(digits, exp10):
    return digits[0] + ("." + digits[1:] if len(digits) > 1 else "") + "e" + str(exp10)


def shortest(bits):
    """format_double's text: repr's digits (dtoa's shortest, nearest) in to_chars' layout."""
    value = exact.bits_value(bits)
    sign = "-" if bits & exact.SIGN_BIT else ""
    if value == 0:
        return sign + "0"
    r = repr(exact.as_float(bits & ~exact.SIGN_BIT))
    mantissa, _, e = r.partition("e")
    whole, _, fraction = mantissa.partition(".")
    if fraction == "0":
        fraction = ""
    digits = (whole + fraction).lstrip("0")
    point = len(whole) + (int(e) if e else 0)  # value = 0.digits * 10^point, before the strip
    point -= len(whole + fraction) - len((whole + fraction).lstrip("0"))
    digits = digits.rstrip("0")
    exp10 = point - 1
    sci = digits[0] + ("." + digits[1:] if len(digits) > 1 else "") + "e" + (
        "-" if exp10 < 0 else "+") + "%02d" % abs(exp10)
    if point <= 0:
        fixed = "0." + "0" * -point + digits
    elif point >= len(digits):
        fixed = str(int(abs(value))) if value.denominator == 1 else digits + "0" * (
            point - len(digits))
    else:
        fixed = digits[:point] + "." + digits[point:]
    return sign + (fixed if len(fixed) <= len(sci) else sci)


def read_texts(rng):
    texts = ["0.1", "123.456", "-2.5e-3", "1e23", "9007199254740993", "4.9e-324", "2.4e-324",
             "2.5e-324", "1.7976931348623157e308", "1.7976931348623158e308", "1e309", "1e-400",
             "2.2250738585072014e-308", "0", "-0", "1e22", "7e22", "0.000001", "123456789e-20"]
    for n, biased in enumerate(EXPONENTS):
        bits = (biased << 52) | rng.getrandbits(52)
        if biased == 2046:
            bits = exact.LARGEST_BITS
        lo = exact.bits_value(bits)
        hi = exact.bits_value(bits + 1) if bits != exact.LARGEST_BITS else Fraction(2) ** 1024
        full, e10 = exact.leading_digits((lo + hi) / 2, 800)
        full = full.rstrip("0")
        for cut in (17, 40, 60):
            if cut < len(full):
                texts.append(text_of(full[:cut], e10))
                texts.append(text_of(str(int(full[:cut]) + 1), e10))
        if n % 3 == 0:  # the exact tie, and a hair over it past 800 digits
            texts.append(text_of(full, e10))
            texts.append(text_of(full + "0" * max(0, 820 - len(full)) + "1", e10))
    # The largest subnormals and the step into the normal range, each tie and its sides.
    for bits in EDGE_BITS:
        full, e10 = exact.leading_digits(
            (exact.bits_value(bits) + exact.bits_value(bits + 1)) / 2, 800)
        full = full.rstrip("0")
        texts += [text_of(full, e10), text_of(full[:17], e10),
                  text_of(str(int(full[:17]) + 1), e10)]
        texts.append(shortest(bits))
    return texts


def write_bits(rng):
    bits = []
    for biased in EXPONENTS:
        b = (biased << 52) | rng.getrandbits(52)
        bits += [b, b + 1 if b != exact.LARGEST_BITS else b - 1, b | exact.SIGN_BIT]
    bits += list(EDGE_BITS)
    for k in range(-1074, 1024, 97):
        b = exact.nearest_bits(Fraction(2) ** k)
        bits += [b, b + 1]
    bits += [exact.nearest_bits(Fraction(1, 10)), exact.nearest_bits(Fraction(10) ** 23),
             0x44ADA56A4B0835C0, 0x44ADA56A4B0835BF, 1, exact.LARGEST_BITS, 0, exact.SIGN_BIT,
             exact.nearest_bits(Fraction(2) ** 60), exact.nearest_bits(Fraction(10) ** 21)]
    for _ in range(60):
        b = rng.getrandbits(64)
        if ((b >> 52) & 0x7FF) != 0x7FF:
            bits.append(b)
    return bits


def c_string(s):
    return '"' + s + '"'


def main():
    rng = random.Random(20261215)
    out = ["// Generated by tests/freestanding/charconv_cases.py (exact rationals); do not edit."]
    out.append("constexpr read_case read_cases[] = {")
    for t in read_texts(rng):
        want = exact.text_bits(t)
        if want is None:
            out.append("    {%s, 0, true}," % c_string(t))
        else:
            out.append("    {%s, 0x%016xULL, false}," % (c_string(t), want))
    out.append("};")
    out.append("constexpr write_case write_cases[] = {")
    for b in write_bits(rng):
        out.append("    {0x%016xULL, %s}," % (b, c_string(shortest(b))))
    out.append("};")
    out.append("constexpr fixed_case fixed_cases[] = {")
    for b in write_bits(rng)[:60]:
        for digits in (0, 2, 6):
            if abs(exact.bits_value(b)) < 10**30:
                out.append("    {0x%016xULL, %d, %s}," % (b, digits,
                                                          c_string(exact.fixed_text(b, digits))))
    for m in range(1, 12):  # exact ties k / 2^m at m - 1 places
        b = exact.nearest_bits(Fraction(5, 2**m))
        out.append("    {0x%016xULL, %d, %s}," % (b, m - 1, c_string(exact.fixed_text(b, m - 1))))
    out.append("};")
    pathlib.Path(sys.argv[1]).write_text("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
