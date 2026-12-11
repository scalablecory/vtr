#!/usr/bin/env python3
"""Exact EDF and bias of the Total and Theo estimators, for the fits in confidence.hpp.

Each estimator is a quadratic form V = x' A x of the phase record x (the functionals
below are written from the definitions in total.hpp and theo.hpp, and confidence_test
checks that they give the library's values). For Gaussian noise x = G w, w white,

    E[V] = tr(A C),  Var[V] = 2 tr((A C)^2),  EDF = 2 E^2 / Var = tr(AC)^2 / tr((AC)^2),

with C = G G'. That is exact for the simulated noise, so the fits are made against
numbers without Monte Carlo spread. The noise models are the ones confidence_test
simulates: white PM (G = I), flicker PM (Kasdin's fractional filter, h_k = h_{k-1}
(k - 1/2) / k), and their sums (each sum lowers alpha by 2). A sum L is applied to the
form instead of to the noise (A -> L' A L, suffix sums of exact coefficients), so
random-walk and higher noises do not cancel huge numbers.

    edf_reference.py            print the table total_edf_test includes (edf_reference.inc)
    edf_reference.py --fit      fit the TOT and MTOT forms in confidence.hpp (worst error)
    edf_reference.py --theo1    print confidence.hpp's Theo1 table
    edf_reference.py --bias     print total.hpp's MTOT bias table and tail fit
    --cache=FILE                keep the grids in FILE.<estimator> (hours under load)
"""
import functools
import sys

import numpy as np


@functools.lru_cache(maxsize=8)
def flicker_coefficients(n):
    h = np.empty(n)
    h[0] = 1.0
    for k in range(1, n):
        h[k] = h[k - 1] * (k - 0.5) / k
    return h


def noise_parts(alpha):
    """(sums p, flicker?) such that x = L^p H w (H = I or the flicker filter)."""
    return {2: (0, False), 1: (0, True), 0: (1, False), -1: (1, True), -2: (2, False),
            -3: (2, True), -4: (3, False)}[alpha]


def suffix(a, times):
    """L' A L applied `times` times: suffix sums along both axes."""
    for _ in range(times):
        a = np.flip(np.cumsum(np.flip(a, 0), 0), 0)
        a = np.flip(np.cumsum(np.flip(a, 1), 1), 1)
    return a


def flicker_sandwich(a):
    """H' A H for the flicker filter H (lower triangular Toeplitz), by FFT correlations:
    (A H)[:, j] = sum_{i >= j} A[:, i] h[i - j], and the same on the other side.
    O(N^2 log N) instead of the O(N^3) of a matrix product."""
    n = a.shape[0]
    h = flicker_coefficients(n)
    size = 1 << (2 * n - 1).bit_length()
    fh = np.conj(np.fft.rfft(h, size))
    x = np.fft.irfft(np.fft.rfft(a, size, axis=1) * fh, size, axis=1)[:, :n]
    return np.fft.irfft(np.fft.rfft(x, size, axis=0) * fh[:, None], size, axis=0)[:n, :]


def moments(a, alpha):
    p, flick = noise_parts(alpha)
    ap = suffix(a, p)
    # tr(A C) and tr((A C)^2) with C = H H': those of the symmetric H' A H.
    b = flicker_sandwich(ap) if flick else ap
    tr = np.trace(b)
    tr2 = np.sum(b * b.T)
    return tr, tr * tr / tr2


def shifted(q, n, starts):
    """Sum of the block q placed at each start (the same functional slid along x)."""
    a = np.zeros((n, n))
    w = q.shape[0]
    for s in starts:
        a[s:s + w, s:s + w] += q
    return a


def rows_avar(m, d):
    c = {2: [1, -2, 1], 3: [-1, 3, -3, 1]}[d]
    r = np.zeros(d * m + 1)
    for k, v in enumerate(c):
        r[k * m] = v
    return r


def form_avar(n, m):
    r = rows_avar(m, 2)
    k = n - 2 * m
    return shifted(np.outer(r, r), n, range(k)) / (2 * m * m * k)


def form_hvar(n, m):
    r = rows_avar(m, 3)
    k = n - 3 * m
    return shifted(np.outer(r, r), n, range(k)) / (6 * m * m * k)


def form_mvar(n, m):
    r = np.zeros(3 * m)
    for k in range(m):
        r[k:k + 2 * m + 1:m] += [1, -2, 1]
    k = n - 3 * m + 1
    return shifted(np.outer(r, r), n, range(k)) / (2 * m ** 4 * k)


def form_totvar(n, m):
    # x* over [-(n-2), 2n-3]: x*[-j] = 2x[0] - x[j], x*[n-1+j] = 2x[n-1] - x[n-1-j].
    def star(i):
        e = np.zeros(n)
        if i < 0:
            e[0] += 2
            e[-i] -= 1
        elif i >= n:
            e[n - 1] += 2
            e[2 * (n - 1) - i] -= 1
        else:
            e[i] += 1
        return e
    r = np.array([star(i - m) - 2 * star(i) + star(i + m) for i in range(1, n - 1)])
    return r.T @ r / (2 * m * m * (n - 2))


def modified_total_rows(m):
    """The 6m averaged second differences of one segment of 3m values, as rows over it."""
    n3 = 3 * m
    h1 = n3 // 2
    h2 = n3 - h1
    big_l = h1 * h2
    # X[k] = (v[k] - v[0]) - (S2 - S1) k / L, as a matrix over v.
    p = np.zeros((n3, n3))
    s1 = np.zeros(n3)
    s2 = np.zeros(n3)
    for k in range(h1):
        s1[k] += 1
        s1[0] -= 1
    for k in range(h2, n3):
        s2[k] += 1
        s2[0] -= 1
    for k in range(n3):
        p[k, k] += 1
        p[k, 0] -= 1
        p[k] -= (s2 - s1) * k / big_l

    def xs(t):
        if t < n3:
            return p[n3 - 1 - t]
        if t < 2 * n3:
            return p[t - n3]
        return p[3 * n3 - 1 - t]

    def a(t):
        return xs(t + 2 * m) - 2 * xs(t + m) + xs(t)

    return np.array([sum(a(j + k) for k in range(m)) for j in range(2 * n3)])


def form_mtotvar(n, m):
    z = modified_total_rows(m)
    segs = n - 3 * m + 1
    return shifted(z.T @ z, n, range(segs)) / (2 * m ** 4 * 6 * m * segs)


def form_htotvar(n, m):
    if m == 1:
        return form_hvar(n, 1)
    z = modified_total_rows(m)  # over y[s .. s + 3m), y[k] = x[k+1] - x[k]
    zx = np.zeros((z.shape[0], 3 * m + 1))
    zx[:, 1:] += z
    zx[:, :-1] -= z
    segs = n - 1 - 3 * m + 1
    return shifted(zx.T @ zx, n, range(segs)) / (6 * m * m * 6 * m * segs)


def form_theo1(n, m):
    h = m // 2
    a = np.zeros((n, n))
    i = np.arange(n - m)
    for d in range(h):
        idx = [i, i + h - d, i + m, i + h + d]
        sgn = [1, -1, 1, -1]
        w = 1.0 / (h - d)
        for p_, sp in zip(idx, sgn):
            for q_, sq in zip(idx, sgn):
                np.add.at(a, (p_, q_), w * sp * sq)
    return a / (0.75 * (n - m) * m * m)


FORMS = {"avar": form_avar, "hvar": form_hvar, "mvar": form_mvar, "totvar": form_totvar,
         "mtotvar": form_mtotvar, "htotvar": form_htotvar, "theo1": form_theo1}

# The noises each estimator converges for (alpha), as confidence.hpp covers them.
NOISES = {"totvar": [0, -1, -2], "mtotvar": [2, 1, 0, -1, -2], "htotvar": [0, -1, -2, -3, -4],
          "theo1": [2, 1, 0, -1, -2]}


def exact(name, n, m, alpha):
    return moments(FORMS[name](n, m), alpha)


# The table total_edf_test checks the shipped functions against: (estimator, N, m) over
# small and large m and short and long records, most of them off the grids the fits and
# the Theo1 table were made on.
MTOT_CELLS = [(3, 1), (10, 1), (100, 1), (32, 2), (48, 4), (64, 4), (100, 6), (96, 8),
              (128, 16), (128, 32), (200, 10), (256, 8), (256, 32), (256, 64), (300, 24),
              (512, 16), (512, 128), (700, 40), (1000, 100), (1024, 32), (1024, 256)]
TABLE = [
    ("totvar", [(64, 4), (64, 16), (64, 32), (100, 1), (128, 8), (150, 6), (256, 16),
                (256, 64), (256, 128), (300, 24), (512, 32), (512, 256), (900, 450),
                (1000, 10), (1024, 300)]),
    ("mtotvar", MTOT_CELLS),
    ("htotvar", [(n + 1, m) for n, m in MTOT_CELLS] + [(101, 1), (257, 1)]),
    ("theo1", [(32, 10), (41, 40), (64, 10), (64, 40), (64, 62), (101, 100), (128, 20),
               (128, 100), (200, 6), (256, 16), (256, 64), (256, 200), (512, 50),
               (512, 400), (1000, 12), (1024, 100), (1024, 800), (1300, 1024)]),
]


def print_table():
    print("// Generated by edf_reference.py: {estimator, N, m, alpha, EDF, E[V] / E[base]}")
    print("// with base MVAR for MTOT, HVAR for HTOT, AVAR for TOT; 0 for Theo1, and for TOT")
    print("// past N / 2 where AVAR has no terms.")
    for name, cells in TABLE:
        for n, m in cells:
            for alpha in NOISES[name]:
                e, edf = exact(name, n, m, alpha)
                if name == "mtotvar":
                    b = exact("mvar", n, m, alpha)[0]
                elif name == "htotvar":
                    b = exact("hvar", n, m, alpha)[0]
                elif name == "totvar" and n >= 2 * m + 1:
                    b = exact("avar", n, m, alpha)[0]
                else:
                    b = 0.0
                bias = e / b if b else 0.0
                print(f'{{"{name}", {n}, {m}, {alpha}, {edf:.10g}, {bias:.10g}}},', flush=True)


# --- The fits shipped in confidence.hpp and total.hpp ------------------------------------

# The grids the fits were made on, (m, r = N / m).
def fit_cells(name):
    if name == "theo1":
        # The table's own nodes: m = 2^1 .. 2^9, t = (N - m) / m = 2^-9 .. 2^3, t m >= 1.
        return [(2 ** k, 2 ** k + int(2.0 ** j * 2 ** k)) for k in range(1, 10)
                for j in range(-9, 4) if 2.0 ** j * 2 ** k >= 1]
    cells = []
    rs = [3, 4, 6, 8, 12, 16, 24, 32, 48, 64]
    for m in (2, 4, 8, 16, 32):
        cells += [(m, r) for r in rs]
    rs2 = [3, 4, 6, 8, 12, 16, 32, 64, 128, 256, 512]
    if name == "totvar":
        rs2 = [1.5, 2] + rs2
    cells += [(1, r) for r in rs2]
    cells += [(m, r) for m in (2, 4) for r in (128, 256, 512)]
    extra = [1.5, 2] if name == "totvar" else []
    cells += [(32, r) for r in extra + [3, 4, 6, 8, 12, 16, 32, 64]]
    cells += [(64, r) for r in extra + [3, 4, 6, 8, 16, 32]]
    if name == "totvar":
        cells += [(m, r) for m in (2, 4, 8, 16) for r in (1.5, 2)]
    cells += [(3, r) for r in (3, 6, 16, 64)] + [(5, r) for r in (3, 6, 16, 64)]
    cells += [(7, r) for r in (3, 8, 32)]
    # Each m below SMALL_M has its own fit in N.
    small = [2, 3, 4, 5, 6, 8, 12, 16, 24, 32, 64, 128]
    cells += [(m, r) for m in range(2, SMALL_M) for r in small]
    # TOT is covered to m = N / 2, MTOT needs N >= 3m.
    rmin = 2 if name == "totvar" else 3
    out = []
    for m, r in cells:
        n = int(round(r * m))
        if 3 <= n <= 2100 and n >= rmin * m and (m, n) not in out:
            out.append((m, n))
    return out


SMALL_M = 8


def grid(name, cache):
    """{(alpha, m, n): edf} over fit_cells, computed or read from the cache (JSON)."""
    import json
    import os
    data = {}
    if cache and os.path.exists(cache):
        data = {tuple(k): v for k, v in json.load(open(cache))}
    for m, n in fit_cells(name):
        nn = n + 1 if name == "htotvar" else n
        if all((a, m, nn) in data for a in NOISES[name]):
            continue
        a = FORMS[name](nn, m)
        for alpha in NOISES[name]:
            data[(alpha, m, nn)] = moments(a, alpha)[1]
        if cache:
            json.dump([[list(k), v] for k, v in data.items()], open(cache, "w"))
    return data


def model_tot(p, r, m):
    return (p[0] * r - p[1] + p[2] / r + (p[5] * r + p[6]) / m) * m * m / (m * m + p[3] * m + p[4])


def model_mtot(p, r, m):
    # No pole in m (a rational factor in m fitted one onto m = 2 for random-walk FM).
    s = r - 3 + 1 / m  # segments per m: (N - 3m + 1) / m
    return (p[0] * s + p[1] + p[2] / (s + p[3]) + (p[4] * s + p[5] + p[6] / (s + p[3])) / m
            + (p[7] * s + p[8] + p[9] / (s + p[3])) / (m * m))


def small_basis(name, n, m):
    """The per-m form below SMALL_M: TOT q . (r, 1, 1/r, 1/r^2) with r = N / m; MTOT
    q . (s, 1, 1/(s+1), 1/(s+1)^2) with s = (N - 3m + 1) / m."""
    if name == "mtotvar":
        s = (n - 3 * m + 1) / m
        return np.array([s, np.ones_like(s), 1 / (s + 1), 1 / (s + 1) ** 2]).T
    r = n / m
    return np.array([r, np.ones_like(r), 1 / r, 1 / r ** 2]).T


def fit(name, cache):
    from scipy.optimize import least_squares
    data = grid(name, cache)
    cells = set(fit_cells(name))
    data = {k: v for k, v in data.items() if (k[1], k[2]) in cells}
    model, starts = {"totvar": (model_tot, [[1.5, 0, 0, 0, 1, 0, 0]]),
                     "mtotvar": (model_mtot, [[1, 1, -1, p3, 0, 0, 0, 0, 0, 0]
                                              for p3 in (0.3, 1, 3)])}[name]
    for alpha in NOISES[name]:
        pts = np.array([(m, n / m, e) for (a, m, n), e in data.items()
                        if a == alpha and m >= SMALL_M])
        m, r, e = pts.T
        fits = [least_squares(lambda p: np.log(np.abs(model(p, r, m)) / e), p0, max_nfev=20000)
                for p0 in starts]
        res = min(fits, key=lambda f: np.max(np.abs(model(f.x, r, m) / e - 1)))
        err = model(res.x, r, m) / e - 1
        print(f"// {name} alpha {alpha}, m >= {SMALL_M}: worst {np.max(np.abs(err)):.4f} "
              f"over {len(e)} cells")
        print("{" + ", ".join(f"{v:.8g}" for v in res.x) + "},")
    for alpha in NOISES[name]:
        worst = 0
        print(f"// {name} alpha {alpha}, m = 1 .. {SMALL_M - 1}")
        print("{", end="")
        for mm in range(1, SMALL_M):
            pts = np.array([(n, e) for (a, m, n), e in data.items() if a == alpha and m == mm])
            n, e = pts.T
            b = small_basis(name, n, mm)
            q, *_ = np.linalg.lstsq(b / e[:, None], np.ones_like(e), rcond=None)
            worst = max(worst, np.max(np.abs(b @ q / e - 1)))
            print("{" + ", ".join(f"{v:.8g}" for v in q) + "},", end="")
        print(f"}}, // worst {worst:.4f}")


def fit_m1(name, data):
    """HTOT at m = 1 (HVAR): q . (N, 1, 1/N, 1/N^2)."""
    for alpha in NOISES[name]:
        pts = np.array([(n, e) for (a, n), e in data.items() if a == alpha])
        n, e = pts.T
        a = small_basis("htotvar", n, 1)
        q, *_ = np.linalg.lstsq(a / e[:, None], np.ones_like(e), rcond=None)
        print(f"// {name} alpha {alpha}, m = 1: worst {np.max(np.abs(a @ q / e - 1)):.4f}")
        print("{" + ", ".join(f"{v:.8g}" for v in q) + "},")


def theo1_table(cache):
    """log(EDF / s) at the nodes, s = m for PM noise (alpha >= 1), 1 otherwise; a node
    below t = 1/m (N < m + 1, no terms) takes the value at t = 1/m."""
    import math
    data = grid("theo1", cache)
    for alpha in NOISES["theo1"]:
        print(f"// alpha {alpha}")
        for k in range(1, 10):
            m = 2 ** k
            row = []
            for j in range(-9, 4):
                jj = max(j, -k)
                n = m + int(2.0 ** jj * m)
                v = data[(alpha, m, n)] / (m if alpha >= 1 else 1)
                row.append(f"{math.log(v):.6f}")
            print("{" + ", ".join(row) + "},")


def bias_table():
    """E[MTOT] / E[MVAR] for m = 1 .. 16, then the tail fit b + c1/m + c2/m^2 by parity."""
    def ratio(m, alpha):
        n = 3 * m + max(8, m)
        return moments(form_mtotvar(n, m), alpha)[0] / moments(form_mvar(n, m), alpha)[0]
    for alpha in NOISES["mtotvar"]:
        print("{" + ", ".join(f"{ratio(m, alpha):.6f}" for m in range(1, 17)) + "},")
    ms = list(range(17, 64)) + [65, 95, 97, 127, 129, 191, 192]
    for alpha in NOISES["mtotvar"]:
        a = np.array([[1, (m % 2 == 0) / m, (m % 2 == 0) / m ** 2, (m % 2) / m, (m % 2) / m ** 2]
                      for m in ms], float)
        y = np.array([ratio(m, alpha) for m in ms])
        c, *_ = np.linalg.lstsq(a, y, rcond=None)
        print(f"// alpha {alpha}: worst {np.max(np.abs(a @ c - y)):.2e}")
        print("{" + ", ".join(f"{v:.8g}" for v in c) + "},")


if __name__ == "__main__":
    cache = next((a.split("=", 1)[1] for a in sys.argv if a.startswith("--cache=")), None)
    if "--fit" in sys.argv:
        fit("totvar", cache and cache + ".totvar")
        fit("mtotvar", cache and cache + ".mtotvar")
        # HTOT at m = 1 is HVAR: its own q0 N + q1 + q2 / N.
        fit_m1("htotvar", {(a, n): exact("hvar", n, 1, a)[1] for n in
                           (4, 5, 6, 8, 12, 16, 32, 64, 128, 256, 512) for a in NOISES["htotvar"]})
    elif "--theo1" in sys.argv:
        theo1_table(cache and cache + ".theo1")
    elif "--bias" in sys.argv:
        bias_table()
    else:
        print_table()
