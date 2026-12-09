#!/usr/bin/env python3
"""The doubles nearest a multiple of pi/2, for sin and cos's reduction tests.

Near x = k pi/2 the reduced argument x - k pi/2 is tiny and the reduction cancels; the
doubles closest to such multiples are the hardest inputs for it. For each k below a
limit this finds the double nearest k pi/2 and its distance, and prints the closest
ones (the review of 2026-12-09 found 3 ulp errors there with a 119-bit pi/2; the
arguments in fmath_test's sin and cos test came from this search, k < 667000, the
Cody-Waite range |x| < 2^19 pi/2).

Run: tools/reference/python libraries/core/fmath/tests/worst_args.py [K_LIMIT] [COUNT]
(mpmath at 200 bits; about a minute for 667000).
"""
import heapq
import sys

from mpmath import mp, mpf, pi, floor, log, fabs

mp.prec = 200


def nearest_double(v):
    """The double nearest the positive mpf v, as (hex string, distance in its ulps)."""
    e = int(floor(log(v, 2)))
    ulp = mpf(2) ** (e - 52)
    m = int(floor(v / ulp + mpf(1) / 2))
    if m >= 1 << 53:
        m //= 2
        ulp *= 2
        e += 1
    d = float(m * ulp)
    return d, fabs(m * ulp - v)


def main():
    limit = int(sys.argv[1]) if len(sys.argv) > 1 else 667000
    count = int(sys.argv[2]) if len(sys.argv) > 2 else 8
    half_pi = pi / 2
    best = []  # (-|x - k pi/2| / |x|, k, x): a max-heap of the closest by relative distance
    for k in range(1, limit):
        v = k * half_pi
        d, dist = nearest_double(v)
        rel = dist / v
        item = (-rel, k, d)
        if len(best) < count:
            heapq.heappush(best, item)
        elif item > best[0]:
            heapq.heapreplace(best, item)
    for neg_rel, k, d in sorted(best, reverse=True):
        print('k = %7d  x = %-24s  |x - k pi/2| / x = %s' % (k, d.hex(), mp.nstr(-neg_rel, 5)))


if __name__ == '__main__':
    main()
