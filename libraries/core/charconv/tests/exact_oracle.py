#!/usr/bin/env python3
"""Checks charconv's double and float conversions against exact rational arithmetic
(`tools/reference/exact_double.py`), not glibc: every power of ten that they are made
with; to_double on midpoints between doubles (the tie, cut short, one unit over and under,
up to 900 digits) at every binary exponent, random texts and the overflow edge; to_float on
the same; format_double's round trip and shortness (as many significant digits as Python's
repr, dtoa's shortest, and as near); format_fixed's digits, ties to even.

    exact_oracle.py [EMULATOR...] PROBE
        PROBE: charconv_exact_probe.cpp built against charconv; EMULATOR: what runs it

Prints a count line per conversion and exits 1 on any mismatch. The ctest test
`charconv_exact_oracle` runs it.
"""
import importlib.util
import pathlib
import random
import subprocess
import sys
from fractions import Fraction

_MODULE = pathlib.Path(__file__).resolve().parents[4] / "tools" / "reference" / "exact_double.py"
_SPEC = importlib.util.spec_from_file_location("exact_double", _MODULE)
exact = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(exact)

exact_bits = exact.nearest_bits
bits_value = exact.bits_value


def run(probe, lines):
    out = subprocess.run(probe, input="\n".join(lines) + "\n", capture_output=True,
                         text=True, check=True).stdout.splitlines()
    assert len(out) == len(lines), (len(out), len(lines))
    return out


def text_of(digits, exp10, neg=False):
    s = digits[0] + ("." + digits[1:] if len(digits) > 1 else "") + "e" + str(exp10)
    return ("-" if neg else "") + s


def around(fr, lengths):
    """The texts of `fr` itself (to 800 digits), cut to each length, and cut one unit up."""
    full, e10 = exact.leading_digits(fr, 800)
    full = full.rstrip("0") or "0"
    texts = [text_of(full, e10)]
    for n in lengths:
        if n < len(full):
            cut = full[:n]
            up = str(int(cut) + 1)
            texts.append(text_of(cut, e10))
            if len(up) == len(cut):
                texts.append(text_of(up, e10))
    texts.append(text_of(full + "0" * max(0, 900 - len(full)) + "1", e10))
    return texts


def read_cases(rng):
    texts = []
    samples = [(biased << 52) | rng.getrandbits(52) for biased in range(2047) for _ in range(2)]
    samples += [0, 1, 2, (1 << 52) - 1, 1 << 52, exact.LARGEST_BITS]
    lengths = (17, 18, 19, 20, 25, 38, 39, 40, 41, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 70,
               100, 200, 400, 767, 799, 800, 801)
    for bits in samples:
        lo = bits_value(bits)
        hi = bits_value(bits + 1) if bits != exact.LARGEST_BITS else Fraction(2) ** 1024
        texts += around((lo + hi) / 2, lengths)
    for _ in range(20000):
        n = rng.choice([1, 2, 5, 15, 17, 19, 20, 25, 40, 60, 100, 300])
        d = str(rng.randint(1, 9)) + "".join(rng.choice("0123456789") for _ in range(n - 1))
        texts.append(text_of(d, rng.randint(-345, 310), rng.random() < 0.5))
    texts += ["1" + "0" * 400 + "e-400", "0" * 500 + "1." + "0" * 500 + "e0",
              "." + "0" * 1000 + "1e1000", "1" * 1000 + "e-1000", "9" * 1000 + "e-693",
              "-0", "-0.0e5", "-1e-400", "-2.4703282292062327e-324", "0e999999"]
    # The overflow edge: the largest double plus half its spacing is a tie that rounds up.
    texts += around(exact.MAX_FINITE + Fraction(2) ** 970, (17, 30, 59, 60, 61, 100, 300))
    return texts


def check_powers(probe):
    """Every power of ten that the conversions use: its top 128 bits, cut off."""
    powers = range(-342, 343)
    bad = 0
    for n, got in zip(powers, run(probe, ["P %d" % n for n in powers])):
        value = Fraction(10) ** n
        # Scaled into [2^127, 2^128).
        shift = 127 - (value.numerator.bit_length() - value.denominator.bit_length())
        scaled = value * Fraction(2) ** shift
        while scaled < 2**127:
            scaled *= 2
        while scaled >= 2**128:
            scaled /= 2
        want = "%032x %d" % (int(scaled), scaled.denominator == 1)
        if got != want:
            bad += 1
            if bad <= 10:
                print("power:", n, "got", got, "want", want)
    print("powers:", len(powers), "mismatches:", bad)
    return bad


def check_reads(probe, rng):
    texts = read_cases(rng)
    bad = 0
    for t, got in zip(texts, run(probe, ["R " + t for t in texts])):
        want = exact.text_bits(t)
        expect = "E 2" if want is None else "B %016x" % want
        if got != expect:
            bad += 1
            if bad <= 10:
                print("read:", t[:60], "length", len(t), "got", got, "want", expect)
    print("reads:", len(texts), "mismatches:", bad)
    return bad


def float_text_bits(text):
    """The bits of the float nearest a decimal text; None past the largest one."""
    value = exact.text_value(text)
    sign = 1 << 31 if text.startswith("-") else 0
    value = abs(value)
    if value == 0:
        return sign
    e = value.numerator.bit_length() - value.denominator.bit_length()
    if Fraction(2) ** e > value:
        e -= 1
    q = max(e - 23, -149)  # the last bit's exponent
    # round() takes a tie to the even number; a carry goes on into the exponent.
    bits = ((q + 149) << 23) + round(value / Fraction(2) ** q)
    return None if bits >= 0x7F800000 else sign | bits


def check_float_reads(probe, rng):
    """to_float on the middles between floats at every exponent, and on random texts."""
    texts = []
    lengths = (8, 9, 10, 17, 18, 19, 20, 21, 25, 30, 38, 45, 60, 61, 100)
    samples = [biased << 23 | rng.getrandbits(23) for biased in range(255) for _ in range(8)]
    for bits in samples + [0, 1, 2, 0x7FFFFF, 0x800000, 0x7F7FFFFF]:
        biased = max(bits >> 23, 1)
        mantissa = bits - ((biased - 1) << 23)  # with the bit that is not stored
        middle = (2 * mantissa + 1) * Fraction(2) ** (biased - 151)
        texts += around(middle, lengths)
    for _ in range(20000):
        n = rng.choice([1, 2, 5, 8, 9, 12, 17, 19, 20, 25, 60])
        d = str(rng.randint(1, 9)) + "".join(rng.choice("0123456789") for _ in range(n - 1))
        texts.append(text_of(d, rng.randint(-50, 40), rng.random() < 0.5))
    texts += [str(2 * k + 1) for k in range(1 << 23, (1 << 23) + 200)]  # ties of 8 digits
    texts += ["0", "-0", "-1e-400", "1e400", "1e-46"]
    bad = 0
    for t, got in zip(texts, run(probe, ["r " + t for t in texts])):
        want = float_text_bits(t)
        expect = "E 2" if want is None else "B %08x" % want
        if got != expect:
            bad += 1
            if bad <= 10:
                print("float:", t[:60], "length", len(t), "got", got, "want", expect)
    print("floats read:", len(texts), "mismatches:", bad)
    return bad


def check_formats(probe, rng):
    bits_list = []
    for _ in range(30000):
        b = rng.getrandbits(64)
        r = rng.random()
        if r < 0.25:
            b &= 0x800FFFFFFFFFFFFF
        elif r < 0.5:
            biased = rng.choice([1, 2, 3, 1023, 1075, 1076, 2044, 2045, 2046])
            b = (b & 0x800FFFFFFFFFFFFF) | (biased << 52)
        if ((b >> 52) & 0x7FF) != 0x7FF:
            bits_list.append(b)
    for k in range(-1074, 1024):  # powers of two and their neighbours
        b = exact_bits(Fraction(2) ** k)
        bits_list += [b, b - 1 if b else 0, b + 1]
    significant = exact.significant_digits
    bad = 0
    for b, text in zip(bits_list, run(probe, ["F %016x" % b for b in bits_list])):
        v = bits_value(b)
        ref = repr(exact.as_float(b))  # dtoa's shortest, not glibc
        ok = exact_bits(exact.text_value(text)) == b
        # A whole number written in full carries the value's own digits (std::to_chars'
        # layout): only its exactness is checked.
        whole = "e" not in text and "." not in text and exact.text_value(text) == v
        if ok and not whole:
            ok = significant(text) <= significant(ref)
            if ok and significant(text) == significant(ref):
                ok = abs(exact.text_value(text) - v) <= abs(exact.text_value(ref) - v)
        if not ok:
            bad += 1
            if bad <= 10:
                print("format: %016x" % b, text, "repr", ref)
    print("formats:", len(bits_list), "mismatches:", bad)
    return bad


def check_fixed(probe, rng):
    cases = []
    for _ in range(20000):
        b = rng.getrandbits(64)
        if rng.random() < 0.5:
            b = (b & 0x800FFFFFFFFFFFFF) | (rng.randint(1023 - 60, 1023 + 60) << 52)
        if ((b >> 52) & 0x7FF) != 0x7FF:
            cases.append((b, rng.choice([0, 1, 2, 3, 6, 17, 20, 40, 60, 330, 1074])))
    for m in range(1, 60):  # exact ties: k / 2^m at m - 1 places
        for k in (1, 3, 5, 7, 9, 11, 13, 1023):
            cases.append((exact_bits(Fraction(k, 2**m)), m - 1))
            cases.append((exact_bits(-Fraction(k, 2**m)), m - 1))
    bad = 0
    for (b, n), got in zip(cases, run(probe, ["X %016x %d" % c for c in cases])):
        want = exact.fixed_text(b, n)
        if got != want:
            bad += 1
            if bad <= 10:
                print("fixed: %016x %d" % (b, n), got[:60], want[:60])
    print("fixed:", len(cases), "mismatches:", bad)
    return bad


def main():
    probe = sys.argv[1:]
    rng = random.Random(20261215)
    bad = (check_powers(probe) + check_reads(probe, rng) + check_formats(probe, rng)
           + check_fixed(probe, rng) + check_float_reads(probe, rng))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
