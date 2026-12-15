"""Exact references for IEEE binary64, in rational arithmetic (fractions.Fraction): the
higher-precision reference CLAUDE.md's floating-point rule asks for, shared by tests and
reviews. Nothing here rounds through a float: a double is its bits, a text its exact value.

    bits_value(bits)        the exact value of a double's bits (finite only)
    nearest_bits(value)     the double nearest a rational, ties to even; None past the
                            largest finite double (the text would overflow)
    text_value(text)        the exact value of a decimal text `-?D*(.D*)?([eE][+-]?D+)?`
    text_bits(text)         the bits a correct reader returns for the text (a signed zero
                            keeps its sign); None past the largest finite double
    leading_digits(v, n)    the first n significant digits of v > 0, truncated, and the
                            decimal exponent of the first
    fixed_text(bits, n)     the double written with n fraction digits, rounded half to even
                            on its exact value
    significant_digits(t)   the significant digits of a decimal text (at least 1)
    as_float(bits)          the Python float with these bits (for repr, dtoa's shortest)

Used by `libraries/core/charconv/tests/exact_oracle.py` (charconv's doubles) and its
search scripts; tested by `tools/tests/test_exact_double.py`.
"""
import struct
from fractions import Fraction

MANTISSA_BITS = 52
EXPONENT_BIAS = 1023
LEAST_EXPONENT = -1074  # the least subnormal's binary exponent
LARGEST_BITS = (2046 << MANTISSA_BITS) | ((1 << MANTISSA_BITS) - 1)
MAX_FINITE = (2**53 - 1) * Fraction(2) ** 971
SIGN_BIT = 1 << 63


def bits_value(bits):
    """The exact value of a finite double's bits."""
    biased = (bits >> MANTISSA_BITS) & 0x7FF
    mantissa = bits & ((1 << MANTISSA_BITS) - 1)
    if biased == 0:
        value = mantissa * Fraction(2) ** LEAST_EXPONENT
    else:
        value = (mantissa | (1 << MANTISSA_BITS)) * Fraction(2) ** (biased - 1075)
    return -value if bits & SIGN_BIT else value


def nearest_bits(value):
    """The bits of the double nearest `value`, ties to even; None when it rounds past the
    largest finite double."""
    value = Fraction(value)
    sign = SIGN_BIT if value < 0 else 0
    num, den = abs(value.numerator), value.denominator
    if num == 0:
        return sign
    # In integers throughout (Fraction's operators reduce by gcd at every step): e is
    # floor(log2(value)), q the exponent of the significand's last bit.
    e = num.bit_length() - den.bit_length()
    if (den << e if e >= 0 else den) > (num if e >= 0 else num << -e):
        e -= 1
    q = max(e - MANTISSA_BITS, LEAST_EXPONENT)
    scaled_num, scaled_den = (num, den << q) if q >= 0 else (num << -q, den)
    m, rest = divmod(scaled_num, scaled_den)
    if 2 * rest > scaled_den or (2 * rest == scaled_den and m & 1):  # half to even
        m += 1
    if m == 2**53:
        m //= 2
        q += 1
    if q > 971:
        return None
    if m < 2**MANTISSA_BITS:
        return sign | m
    return sign | ((q + MANTISSA_BITS + EXPONENT_BIAS) << MANTISSA_BITS) | (m - 2**MANTISSA_BITS)


def as_float(bits):
    return struct.unpack("<d", struct.pack("<Q", bits))[0]


def text_value(text):
    """The exact value of a decimal text (a sign, digits, a point, an exponent)."""
    t = text.lower()
    exponent = 0
    if "e" in t:
        t, e = t.split("e")
        exponent = int(e)
    negative = t.startswith("-")
    t = t.lstrip("-")
    whole, _, fraction = t.partition(".")
    value = int((whole + fraction) or "0") * Fraction(10) ** (exponent - len(fraction))
    return -value if negative else value


def text_bits(text):
    """The bits a correct reader returns for a decimal text: nearest_bits of its value,
    with the text's sign kept on a zero ("-0", "-1e-400"); None past the largest double."""
    bits = nearest_bits(text_value(text))
    if bits == 0 and text.startswith("-"):
        return SIGN_BIT
    return bits


def leading_digits(value, n):
    """The first n significant digits of `value` > 0 (truncated), and the decimal exponent
    of the first: value = 0.d1d2... * 10^(exponent + 1)."""
    num, den = value.numerator, value.denominator
    k = 0
    while num < den:
        num *= 10
        k += 1
    while num >= 10 * den:
        den *= 10
        k -= 1
    return str(num * 10 ** (n - 1) // den), -k


def fixed_text(bits, n):
    """The double's text with n fraction digits, rounded half to even on its exact value
    (a negative value keeps its sign, a negative zero included)."""
    rounded = round(abs(bits_value(bits)), n)
    s = str(int(rounded * 10**n)).rjust(n + 1, "0")
    s = s[:-n] + "." + s[-n:] if n else s
    return ("-" if bits & SIGN_BIT else "") + s


def significant_digits(text):
    """The significant digits of a decimal text, leading and trailing zeros not counted."""
    s = text.lower().split("e")[0].lstrip("-").replace(".", "").strip("0")
    return len(s) or 1
