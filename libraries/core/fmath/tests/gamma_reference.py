#!/usr/bin/env python3
"""Reference values of the regularized incomplete gamma for fmath_test (reviews M3T-10,
NM-4, NM-5).

Prints C++ rows {a, x, P, Q}, each P and Q the double nearest the exact value, as
hexadecimal doubles:
  - a log-spaced over [0.005, 5e4], x at multiples of a on both sides of the transition
    and, for small a, near 1 (where Q used to be formed as 1 - P); by mpmath at 400
    digits through the positive-term series;
  - a from 1e-6 to 0.9 with x up to a + 1, where Q is the small tail (review NM-5), and
    a from 1e-300 to 1e-10 above it;
  - a from 100 to 1e15, x within a few standard deviations sqrt(a) of a and at
    |x / a - 1| near 1/2 (Temme's expansion and the series meeting; review NM-4); by
    mpmath's gammainc up to 1e9 and above by Temme's expansion at 50 digits with exact
    coefficients (gammainc does not finish at 1e15), each checked against the other
    and the series where they overlap;
  - the review's worst arguments.
Rows where P or Q is below the normal range are left out. Regenerate with:
    tools/reference/python libraries/core/fmath/tests/gamma_reference.py > gamma_reference.inc
"""
import mpmath

DPS_SERIES = 400
mpmath.mp.dps = DPS_SERIES  # also for the grid of a, so its values stay as they were


def hexd(v):
    return float(v).hex()


def lower_series(a, x):
    """P(a, x) = x^a e^-x / Gamma(a + 1) * sum x^n / ((a + 1) ... (a + n)): positive
    terms only, so no cancellation (mpmath's own 1F1 gives up for large a)."""
    term, total, n = mpmath.mpf(1), mpmath.mpf(1), 0
    while True:
        n += 1
        term *= x / (a + n)
        total += term
        if term < total * mpmath.mpf(10) ** (-mpmath.mp.dps):
            break
    return mpmath.exp(a * mpmath.log(x) - x - mpmath.loggamma(a + 1)) * total


def by_series(a, x):
    with mpmath.workdps(DPS_SERIES):
        am, xm = mpmath.mpf(a), mpmath.mpf(x)
        p = lower_series(am, xm)
        return p, 1 - p  # at 400 digits 1 - P keeps every digit of any Q above 1e-306


def by_gammainc(a, x):
    """mpmath's upper incomplete gamma (it finishes up to a = 1e9; its lower one does not
    converge there); below x = a, where P is the small tail, P by the positive series."""
    with mpmath.workdps(60):
        am, xm = mpmath.mpf(a), mpmath.mpf(x)
        q = mpmath.gammainc(am, xm, mpmath.inf, regularized=True)
        return (lower_series(am, xm) if x < a else 1 - q), q


TEMME = None


def by_temme(a, x):
    """Temme's expansion at 50 digits with the exact rational coefficients, all nine terms
    in 1/a and every Taylor term the recurrence gives (temme_coefficients.py), for
    a >= 1e11, where the first omitted term, c_9 / a^9, is below 1e-99. It is the method
    fmath uses for |x/a - 1| <= 1/2, so it checks the double-precision evaluation, not
    the expansion; the expansion is checked against gammainc (main)."""
    global TEMME
    import temme_coefficients
    if TEMME is None:
        TEMME = temme_coefficients.coefficients()
    with mpmath.workdps(50):
        am, xm = mpmath.mpf(a), mpmath.mpf(x)
        lam = xm / am
        eta = mpmath.sign(lam - 1) * mpmath.sqrt(2 * (lam - 1 - mpmath.log(lam)))
        s = mpmath.mpf(0)
        for k, ck in enumerate(TEMME):
            v = mpmath.mpf(0)
            for c in reversed(ck):
                v = v * eta + mpmath.mpf(c.numerator) / c.denominator
            s += v / am**k
        r = mpmath.exp(-am * eta**2 / 2) / mpmath.sqrt(2 * mpmath.pi * am) * s
        z = eta * mpmath.sqrt(am / 2)
        return mpmath.erfc(-z) / 2 - r, mpmath.erfc(z) / 2 + r


def by_large(a, x):
    return by_gammainc(a, x) if a <= 1e9 else by_temme(a, x)


def rows():
    n = 24
    lo, hi = mpmath.log(mpmath.mpf("0.005")), mpmath.log(mpmath.mpf("5e4"))
    for i in range(n):
        a = float(mpmath.exp(lo + (hi - lo) * i / (n - 1)))
        xs = [a * f for f in (0.05, 0.3, 0.6, 0.9, 1.0, 1.1, 1.6, 3.0)]
        if a < 0.01:
            xs += [0.5, 0.9, 1.0, 1.2]
        for x in xs:
            yield (a, x) + by_series(a, x)
    # Small a, Q the small tail (it is formed directly below x = a + 1).
    for a in (1e-6, 1e-4, 0.001, 0.003, 0.005, 0.01, 0.03, 0.1, 0.3, 0.6, 0.9):
        for x in (1e-3, 0.1, 0.5, 0.9, 1.0, 1.3, 0.999 * (a + 1)):
            if x < a + 1:
                yield (a, x) + by_series(a, x)
    # Tiny a above x = a + 1, where the prefix's a exp(a log x - x - lgamma(1 + a)) form
    # avoids the Stirling error's cancellation (about |log a| / 2).
    for a in (1e-300, 1e-100, 1e-20, 1e-10):
        for x in (1.5, 3.0, 10.0):
            yield (a, x) + by_series(a, x)
    # Large a: Temme's expansion within |x / a - 1| <= 1/2, the series and fraction beyond.
    for a in (100.0, 1e3, 1e5, 1e7, 1e9, 1e11, 1e13, 1e15):
        s = a**0.5
        xs = [a + k * s for k in (-30, -10, -3, -1, -0.25, 0, 0.25, 1, 3, 10, 30)]
        xs += [a * f for f in (0.48, 0.52, 1.48, 1.52)]
        for x in (float(x) for x in xs if x > 0):
            yield (a, x) + (by_series(a, x) if a <= 1e3 else by_large(a, x))
    # The reviews' worst arguments (NM-4, NM-5).
    for a, x in ((1e7, 1e7), (1e8, 1e8), (1e9, 1e9), (5000.0, 8100.0), (3000.0, 1450.0),
                 (1431.0, 1057.0), (0.005, 1.0), (0.005, 0.9), (0.01, 1.0)):
        yield (a, x) + (by_series(a, x) if a < 1e5 else by_large(a, x))


def main():
    # The methods agree where they overlap: the series with gammainc, and Temme's
    # expansion with gammainc (at a = 1e9 its omitted terms are below 1e-81), out to
    # 30 standard deviations and to |x/a - 1| = 0.52 on both sides.
    for a, x in ((1e3, 1050.0), (1e3, 900.0), (1e3, 1e3 + 30 * 1e3**0.5)):
        for u, v in zip(by_series(a, x), by_gammainc(a, x)):
            assert abs(u - v) <= mpmath.mpf("1e-40") * v, (a, x, u, v)
    for x in (1e9 - 30 * 1e9**0.5, 1e9 + 1e9**0.5, 1e9 + 30 * 1e9**0.5, 0.52e9, 1.48e9):
        for u, v in zip(by_temme(1e9, x), by_gammainc(1e9, x)):
            assert abs(u - v) <= mpmath.mpf("1e-40") * v, (x, u, v)
    print("// Generated by gamma_reference.py (mpmath): {a, x, P(a, x), Q(a, x)}.")
    for a, x, p, q in rows():
        if p < mpmath.mpf("1e-306") or q < mpmath.mpf("1e-306"):
            continue  # below the normal range: not a relative-accuracy row
        print(f"{{{hexd(a)}, {hexd(x)}, {hexd(p)}, {hexd(q)}}},")


if __name__ == "__main__":
    main()
