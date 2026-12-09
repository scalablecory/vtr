#!/usr/bin/env python3
"""Exact reference values for the stability tests (writes golden.inc next to this file).

Each estimator is written directly from its published definition with fractions.Fraction:
no prefix sums, no integer scaling, no orthogonal polynomials, so it shares none of the
C++ implementation's tricks. Sources: NIST SP 1065 (Riley 2008) for AVAR, HVAR, MVAR,
TVAR, TOTVAR, MTOTVAR, TTOTVAR, HTOTVAR, Theo1, TheoBR, TheoH; Vernotte et al. 2016 and
allantools for PVAR; Lantz et al. 2019 for GCOVAR; Galleani and Tavella for DAVAR;
ITU-T G.810 for MTIE and TIE rms. Holdover fits use the normal equations.

The input series come from splitmix64 with fixed seeds, generated identically by
series.hpp in the C++ tests. Run: python3 reference.py (a few seconds).
"""
import os
from fractions import Fraction

MASK = (1 << 64) - 1


class SplitMix:
    def __init__(self, seed):
        self.s = seed

    def next(self):
        self.s = (self.s + 0x9E3779B97F4A7C15) & MASK
        z = self.s
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK
        return z ^ (z >> 31)


def series(seed, n, drift, offset):
    """Quadratic drift + random walk + white phase noise, integer phase units."""
    r = SplitMix(seed)
    rw = 0
    out = []
    for k in range(n):
        rw += (r.next() >> 54) - 512
        white = (r.next() >> 52) - 2048
        out.append(offset + drift * k * k + rw + white)
    return out


def white(seed, n, amp_shift):
    r = SplitMix(seed)
    return [(r.next() >> amp_shift) - (1 << (63 - amp_shift)) for _ in range(n)]


def avar(x, m, tau0):
    n = len(x)
    s = sum((x[i + 2 * m] - 2 * x[i + m] + x[i]) ** 2 for i in range(n - 2 * m))
    return Fraction(s, 2 * m * m * tau0 * tau0 * (n - 2 * m))


def hvar(x, m, tau0):
    n = len(x)
    s = sum((x[i + 3 * m] - 3 * x[i + 2 * m] + 3 * x[i + m] - x[i]) ** 2 for i in range(n - 3 * m))
    return Fraction(s, 6 * m * m * tau0 * tau0 * (n - 3 * m))


def mvar(x, m, tau0):
    n = len(x)
    tau = m * tau0
    s = 0
    for j in range(n - 3 * m + 1):
        inner = sum(x[i + 2 * m] - 2 * x[i + m] + x[i] for i in range(j, j + m))
        s += inner * inner
    return Fraction(s, 2 * m * m * tau * tau * (n - 3 * m + 1))


def tvar(x, m, tau0):
    return Fraction((m * tau0) ** 2, 3) * mvar(x, m, tau0)


def pvar(x, m, tau0):
    if m == 1:
        return avar(x, 1, tau0)
    n = len(x)
    windows = n - 2 * m + 1
    s = Fraction(0)
    for i in range(windows):
        c = sum((Fraction(m - 1, 2) - k) * (x[i + k] - x[i + k + m]) for k in range(m))
        s += c * c
    return 72 * s / (windows * m ** 4 * (m * tau0) ** 2)


def tie_ms(x, m):
    n = len(x)
    return Fraction(sum((x[i + m] - x[i]) ** 2 for i in range(n - m)), n - m)


def mtie(x, m):
    return max(max(x[i:i + m + 1]) - min(x[i:i + m + 1]) for i in range(len(x) - m))


def gcovar(a, b, m, tau0):
    n = len(a)
    s = sum((a[i + 2 * m] - 2 * a[i + m] + a[i]) * (b[i + 2 * m] - 2 * b[i + m] + b[i])
            for i in range(n - 2 * m))
    return Fraction(s, 2 * m * m * tau0 * tau0 * (n - 2 * m))


def totvar(x, m, tau0):
    n = len(x)

    def xs(i):
        if i < 0:
            return 2 * x[0] - x[-i]
        if i >= n:
            return 2 * x[n - 1] - x[2 * (n - 1) - i]
        return x[i]

    s = sum((xs(i - m) - 2 * xs(i) + xs(i + m)) ** 2 for i in range(1, n - 1))
    return Fraction(s, 2 * (m * tau0) ** 2 * (n - 2))


def detrend_extend(seg, m):
    """Half-average slope removal, then uninverted even reflection to 9m points."""
    h1 = (3 * m) // 2
    h2 = 3 * m - h1
    mean1 = Fraction(sum(seg[:h1]), h1)
    mean2 = Fraction(sum(seg[h2:]), h1)
    slope = (mean2 - mean1) / h2
    x0 = [v - slope * i for i, v in enumerate(seg)]
    return x0[::-1] + x0 + x0[::-1]


def mtotvar(x, m, tau0):
    n = len(x)
    total = Fraction(0)
    for s in range(n - 3 * m + 1):
        xs = detrend_extend(x[s:s + 3 * m], m)
        inner = Fraction(0)
        for i in range(6 * m):
            z = Fraction(sum(xs[j + 2 * m] - 2 * xs[j + m] + xs[j] for j in range(i, i + m)), m)
            inner += z * z
        total += inner / (6 * m)
    return total / (2 * (m * tau0) ** 2 * (n - 3 * m + 1))


def ttotvar(x, m, tau0):
    return Fraction((m * tau0) ** 2, 3) * mtotvar(x, m, tau0)


def htotvar(x, m, tau0):
    if m == 1:
        return hvar(x, 1, tau0)
    y = [Fraction(x[k + 1] - x[k], tau0) for k in range(len(x) - 1)]
    ny = len(y)
    total = Fraction(0)
    for s in range(ny - 3 * m + 1):
        ys = detrend_extend(y[s:s + 3 * m], m)
        inner = Fraction(0)
        for i in range(6 * m):
            avg = [Fraction(sum(ys[i + o + k] for k in range(m)), m) for o in (0, m, 2 * m)]
            hv = avg[2] - 2 * avg[1] + avg[0]
            inner += hv * hv
        total += inner / (6 * m)
    return total / (6 * (ny - 3 * m + 1))


_theo1_cache = {}


def theo1(x, m, tau0):
    """SP 1065 eq. 30, with Howe and Peppler's 0.75 in the normalization."""
    key = (id(x), m, tau0)
    if key in _theo1_cache:
        return _theo1_cache[key]
    n = len(x)
    h = m // 2
    s = Fraction(0)
    for d in range(h):
        inner = 0
        for i in range(n - m):
            t = (x[i] - x[i - d + h]) + (x[i + m] - x[i + d + h])
            inner += t * t
        s += Fraction(inner, h - d)
    v = s / (Fraction(3, 4) * (n - m) * (m * tau0) ** 2)
    _theo1_cache[key] = v
    return v


def theobr(x, m, tau0):
    """SP 1065 eq. 33: n = floor(N/6 - 3), capped so AVAR(9 + 3n) has a term."""
    n = len(x)
    k = min(n // 6 - 3, (n - 19) // 6)
    ratio = sum(avar(x, 9 + 3 * i, tau0) / theo1(x, 12 + 4 * i, tau0) for i in range(k + 1))
    return ratio / (k + 1) * theo1(x, m, tau0)


def theoh(x, tau4, tau0):
    """SP 1065 eq. 34: k the largest tau within 20% of T = (N - 1) tau0."""
    k = (len(x) - 1) // 5
    if tau4 % 4 == 0 and tau4 // 4 <= k:
        return avar(x, tau4 // 4, tau0)
    return theobr(x, tau4 // 3, tau0)


def solve(a, b):
    """Gauss-Jordan elimination over Fractions."""
    n = len(b)
    a = [row[:] + [b[i]] for i, row in enumerate(a)]
    for c in range(n):
        p = next(r for r in range(c, n) if a[r][c] != 0)
        a[c], a[p] = a[p], a[c]
        for r in range(n):
            if r != c and a[r][c] != 0:
                f = a[r][c] / a[c][c]
                a[r] = [u - f * v for u, v in zip(a[r], a[c])]
    return [a[i][n] / a[i][i] for i in range(n)]


def fit_predict(win, order, h):
    w = len(win)
    deg = order + 1
    ata = [[Fraction(sum(k ** (i + j) for k in range(w))) for j in range(deg)] for i in range(deg)]
    aty = [Fraction(sum(k ** i * v for k, v in enumerate(win))) for i in range(deg)]
    c = solve(ata, aty)
    t = w - 1 + h
    return sum(c[i] * t ** i for i in range(deg))


def holdover_stats(x, w, order, h):
    errs = []
    for t in range(w - 1, len(x) - h):
        errs.append(x[t + h] - fit_predict(x[t - w + 1:t + 1], order, h))
    n = len(errs)
    return sum(errs) / n, sum(e * e for e in errs) / n, max(abs(e) for e in errs), n


def main():
    n = 256
    tau0 = 1000
    x = series(1, n, 3, 10 ** 12)
    wa = white(2, n, 50)
    wb = white(3, n, 50)
    a = [v + e for v, e in zip(x, wa)]
    b = [v + e for v, e in zip(x, wb)]
    rows = []

    def add(name, m, v, exact=True):
        v = Fraction(v)
        if not exact:
            # Compared within a relative tolerance: 40 decimal places is plenty, and the
            # exact fraction (thousands of digits for TheoBR) would not fit the test's
            # 1024-bit parse.
            v = Fraction(round(v * 10 ** 40), 10 ** 40)
        assert v.numerator.bit_length() < 1000 and v.denominator.bit_length() < 1000, name
        rows.append((name, m, v.numerator, v.denominator, exact))

    for m in (1, 2, 3, 5, 8, 16, 42):
        add("avar", m, avar(x, m, tau0))
        add("hvar", m, hvar(x, m, tau0))
        add("mvar", m, mvar(x, m, tau0))
        add("tvar", m, tvar(x, m, tau0))
        add("pvar", m, pvar(x, m, tau0))
        add("tie_ms", m, tie_ms(x, m))
        add("mtie", m, mtie(x, m))
        add("gcovar", m, gcovar(a, b, m, tau0))
        add("davar64", m, avar(x[n - 64:], m, tau0) if 2 * m < 64 else 0)
    for m in (1, 2, 3, 7, 16, 85, 255):
        add("totvar", m, totvar(x, m, tau0))
    for m in (1, 2, 3, 7, 16):
        add("mtotvar", m, mtotvar(x, m, tau0))
        add("ttotvar", m, ttotvar(x, m, tau0))
        add("htotvar", m, htotvar(x, m, tau0))
    for m in (2, 10, 40, 100, 180, 200):
        add("theo1", m, theo1(x, m, tau0), exact=(m // 2) <= 88)
    for m in (12, 40, 100):
        add("theobr", m, theobr(x, m, tau0), exact=False)
    for tau4 in (4, 40, 204, 300):
        add("theoh", tau4, theoh(x, tau4, tau0), exact=(tau4 % 4 == 0 and tau4 // 4 <= 51))
    for order in (1, 2):
        for h in (1, 5, 17):
            mean, ms, worst, count = holdover_stats(x, 20, order, h)
            add("holdover%d_mean" % order, h, mean)
            add("holdover%d_ms" % order, h, ms)
            add("holdover%d_worst" % order, h, worst)
            add("holdover%d_count" % order, h, count)
        for h in range(1, 11):
            add("trajectory%d" % order, h, x[100 + h] - fit_predict(x[81:101], order, h))

    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "golden.inc")
    with open(path, "w") as f:
        f.write("// Generated by reference.py: exact values from the published definitions.\n")
        f.write("// Series: series.hpp (n = 256, tau0 = 1000). Do not edit.\n")
        for name, m, num, den, exact in rows:
            f.write('{"%s", %d, "%d", "%d", %s},\n' % (name, m, num, den, "true" if exact else "false"))
    print("wrote %d rows to %s" % (len(rows), path))


if __name__ == "__main__":
    main()
