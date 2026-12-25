"""The coefficients of <vtr/fmath/single.hpp>, for include/vtr/fmath/detail/single_tables.hpp.

Prints each polynomial as whole numbers in its scale, with the largest error of the rounded
one, relative to the function; then the constants. The polynomials go through the function at
Chebyshev's points, which misses the best possible ones by about a bit. It calculates with 80
digits and needs nothing but Python: python3 single_coefficients.py
"""

from collections.abc import Callable
from decimal import ROUND_HALF_EVEN, Decimal, getcontext

getcontext().prec = 80
Function = Callable[[Decimal], Decimal]
TINY = Decimal(10) ** -75
ONE = Decimal(1)
LN2 = Decimal(2).ln()


def series(first: Decimal, factor: Callable[[int], Decimal]) -> Decimal:
    """The sum of terms, each the one before it times factor(n), n from 1."""
    total, term, n = first, first, 1
    while abs(term) > TINY * abs(total):
        term *= factor(n)
        total += term
        n += 1
    return total


def arctangent(x: Decimal) -> Decimal:
    """atan(x), its argument halved until the series is quick."""
    halvings = 0
    while abs(x) > Decimal("0.05"):
        x = x / (1 + (1 + x * x).sqrt())
        halvings += 1
    square, power, total, n = x * x, x, x, 1
    while power and abs(power) > TINY * abs(total):
        power *= -square
        n += 2
        total += power / n
    return total * 2**halvings


PI = 4 * arctangent(ONE)


def polynomial(name: str, function: Function, low: Decimal, high: Decimal,
               terms: int, bits: int) -> None:
    """One table: function on [low, high] by so many coefficients, scaled by 2^bits."""
    nodes = []
    for k in range(terms):
        angle = PI * (2 * k + 1) / (2 * terms)
        cosine = series(ONE, lambda n, a=angle: -a * a / ((2 * n - 1) * (2 * n)))
        nodes.append((low + high) / 2 + (high - low) / 2 * cosine)
    # Newton's divided differences, then multiplied out.
    differences = [function(x) for x in nodes]
    for order in range(1, terms):
        for i in range(terms - 1, order - 1, -1):
            differences[i] = (differences[i] - differences[i - 1]) / (nodes[i] - nodes[i - order])
    powers = [Decimal(0)] * terms
    for i in range(terms - 1, -1, -1):
        powers = [
            (powers[k - 1] if k else Decimal(0)) - nodes[i] * powers[k] for k in range(terms)
        ]
        powers[0] += differences[i]
    whole = [int((c * 2**bits).to_integral_value(ROUND_HALF_EVEN)) for c in powers]
    worst = Decimal(0)
    for step in range(501):
        x = low + (high - low) * step / 500
        value = sum(c * x**k if k else Decimal(c) for k, c in enumerate(whole)) / Decimal(2**bits)
        worst = max(worst, abs(value / function(x) - 1))
    print(f"{name}: scale 2^{bits}, error 2^{float(worst.ln() / LN2):.1f}")
    print("   ", ", ".join(str(c) for c in whole))


def cube_root(x: Decimal) -> Decimal:
    """The cube root of a positive number."""
    return (x.ln() / 3).exp()


def exp2_quotient(f: Decimal) -> Decimal:
    """(2^f - 1) / f."""
    return LN2 * series(ONE, lambda n: f * LN2 / (n + 1)) if f else LN2


def log1p_rest(f: Decimal) -> Decimal:
    """(log(1 + f) - f + f^2 / 2) / f^3."""
    if abs(f) < Decimal("1e-20"):
        return ONE / 3
    return ((1 + f).ln() - f + f * f / 2) / f**3


def sine_quotient(z: Decimal) -> Decimal:
    """sin(pi / 2 y) / y, where z = y^2."""
    square = PI * PI / 4 * z
    return PI / 2 * series(ONE, lambda n: -square / ((2 * n) * (2 * n + 1))) if z else PI / 2


def cosine(z: Decimal) -> Decimal:
    """cos(pi / 2 y), where z = y^2."""
    square = PI * PI / 4 * z
    return series(ONE, lambda n: -square / ((2 * n - 1) * (2 * n))) if z else ONE


def arctangent_quotient(z: Decimal) -> Decimal:
    """atan(q) / q, where z = q^2."""
    return arctangent(z.sqrt()) / z.sqrt() if z else ONE


def cube_root_quotient(f: Decimal) -> Decimal:
    """((1 + f)^(1/3) - 1) / f."""
    return (cube_root(1 + f) - 1) / f if abs(f) > Decimal("1e-20") else ONE / 3


def constant(name: str, value: Decimal, bits: int) -> None:
    """One constant as a whole number."""
    print(f"{name}: {hex(int((value * 2**bits).to_integral_value(ROUND_HALF_EVEN)))}, 2^{bits}")


def main() -> None:
    """Prints everything."""
    root = Decimal(2).sqrt()
    zero, quarter = Decimal(0), ONE / 4
    polynomial("exp2", exp2_quotient, Decimal("-0.75"), ONE, 10, 31)
    polynomial("log1p", log1p_rest, 1 / root - 1, root - 1, 13, 32)
    polynomial("sine", sine_quotient, zero, quarter, 6, 30)
    polynomial("cosine", cosine, zero, quarter, 6, 30)
    polynomial("arctangent", arctangent_quotient, zero, ONE, 13, 30)
    polynomial("cube_root", cube_root_quotient, zero, ONE, 12, 32)
    constant("log2(e)", 1 / LN2, 63)
    constant("ln 2", LN2, 56)
    constant("pi", PI, 61)
    constant("2/pi", 2 / PI, 32)
    constant("2^(1/3)", cube_root(Decimal(2)), 31)
    constant("2^(2/3)", cube_root(Decimal(4)), 31)
    bits = int(2 / PI * 2**224)
    print("2/pi in 32-bit words:")
    print("   ", ", ".join(f"0x{(bits >> (192 - 32 * i)) & 0xFFFFFFFF:08x}" for i in range(7)))


if __name__ == "__main__":
    main()
