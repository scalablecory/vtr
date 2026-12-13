#!/usr/bin/env python3
"""Independent research audit of the deliberately expanded digital_probe model.

Hypothetical parts only: not a recovered product BOM, shipped DSP implementation,
or recommendation to execute an order-six direct-form recurrence. The audited
coefficients come from digital_probe; this file does NOT use its Schur test or
bilinear-transform routine to decide stability. Exact Fraction arithmetic maps
P(z) to an s-plane polynomial and constructs a separate Routh table.

Only Python's standard library is used. Run this file directly. Stability claims
concern the exact polynomial represented by stored rounded coefficients, not the
arithmetic errors, controls, noise or sound of a running filter. The formal value
of an unstable transfer at z=1 is not a settled DC response.
"""

import math
import struct
import unittest
from fractions import Fraction as Q

from digital_probe import coefficients, hypothetical_parts, rounded


def inverse_bilinear_polynomial(z_descending):
    """P(z), descending powers -> (1-s)^n P((1+s)/(1-s)), ascending s.

    This binomial construction is independent of digital_probe.bilinear. A
    right-half-plane root here corresponds to a root of P outside the unit disk.
    The positive scale of s is immaterial to this stability classification.
    """
    n = len(z_descending) - 1
    result = [Q(0)] * (n + 1)
    for i, value in enumerate(z_descending):
        for j in range(n - i + 1):
            for k in range(i + 1):
                result[j + k] += (
                    value * math.comb(n - i, j) * math.comb(i, k) * (-1) ** k
                )
    return result


def routh_right_half_plane_count(s_ascending):
    """Exact ordinary Routh table, for the nondegenerate audited cases only.

    Zero leading terms, zero pivots and zero rows require special handling not
    supplied by this small review harness. Reject them rather than make a broad
    stability claim. This is not a reusable production solver.
    """
    if len(s_ascending) < 2 or not s_ascending[-1]:
        raise ValueError('unsupported constant/reduced-degree polynomial')
    descending = list(reversed(s_ascending))
    n = len(descending) - 1
    columns = (n + 2) // 2
    first = descending[::2]
    second = descending[1::2]
    rows = [
        first + [Q(0)] * (columns - len(first)),
        second + [Q(0)] * (columns - len(second)),
    ]
    for _ in range(2, n + 1):
        upper, previous = rows[-2:]
        if not previous[0]:
            raise ValueError('unsupported zero Routh pivot or row')
        row = [
            (previous[0] * upper[j + 1] - upper[0] * previous[j + 1]) / previous[0]
            for j in range(columns - 1)
        ] + [Q(0)]
        rows.append(row)
    if any(not row[0] for row in rows):
        raise ValueError('unsupported imaginary-axis or degenerate Routh case')
    signs = [row[0] > 0 for row in rows]
    return sum(left != right for left, right in zip(signs, signs[1:]))


def trim(polynomial):
    while polynomial and not polynomial[-1]:
        polynomial.pop()
    return polynomial


def polynomial_remainder(dividend, divisor):
    """Exact Euclidean division for ascending powers of an ordinary variable."""
    work = trim(list(dividend))
    divisor = trim(list(divisor))
    if not divisor:
        raise ValueError('zero polynomial divisor')
    while work and len(work) >= len(divisor):
        offset = len(work) - len(divisor)
        scale = work[-1] / divisor[-1]
        for i, value in enumerate(divisor):
            work[offset + i] -= scale * value
        trim(work)
    return work


def polynomial_gcd_degree(left, right):
    left, right = trim(list(left)), trim(list(right))
    while right:
        left, right = right, polynomial_remainder(left, right)
    return len(left) - 1


def polynomial_at_z(descending, z):
    value = Q(0)
    for coefficient in descending:
        value = value * z + coefficient
    return value


def exact_nearest_f32(value):
    """Check direct nearest-even rounding of these small finite coefficients.

    Use the normal double->float32 conversion only as a candidate seed, then
    compare its two neighboring float32 values against the original rational.
    This checks that double rounding did not create the reported counterexample.
    Not a general converter for huge/overflowing values or arbitrary formats.
    """
    seed = struct.unpack('!f', struct.pack('!f', float(value)))[0]
    bits = struct.unpack('!I', struct.pack('!f', seed))[0]
    candidates = []
    for candidate_bits in range(max(0, bits - 1), min(2**32, bits + 2)):
        candidate = struct.unpack('!f', struct.pack('!I', candidate_bits))[0]
        if math.isfinite(candidate):
            exact = Q(candidate)
            candidates.append((abs(exact - value), candidate_bits & 1, exact))
    return min(candidates)[2]


class IndependentDigitalAudit(unittest.TestCase):
    def test_inverse_mapping_and_routh_known_cases(self):
        # Roots 0.5, -0.5 map into the left half plane; +/-2 map to the right.
        cases = (
            ([Q(1), Q('-0.5')], 0),
            ([Q(1), Q('0.5')], 0),
            ([Q(1), Q(-2)], 1),
            ([Q(1), Q(2)], 1),
            ([Q(1), Q('-2.25'), Q('.5')], 1),  # roots 2 and 0.25
        )
        for polynomial, expected in cases:
            with self.subTest(polynomial=polynomial):
                self.assertEqual(
                    routh_right_half_plane_count(inverse_bilinear_polynomial(polynomial)),
                    expected,
                )
        # Reciprocal roots 2 and 0.5 map to symmetric +/-1/3, producing a
        # zero Routh row. The deliberately limited harness must reject it.
        with self.assertRaises(ValueError):
            routh_right_half_plane_count(
                inverse_bilinear_polynomial([Q(1), Q('-2.5'), Q(1)])
            )

    def test_exact_inverse_mapping_and_routh_count_table(self):
        expected = {
            10000: (0, 0, 0),
            11111: (0, 0, 0),
            44100: (0, 1, 0),
            48000: (0, 2, 0),
            96000: (0, 2, 0),
            192000: (0, 1, 0),
        }
        for rate, counts in expected.items():
            _, exact = coefficients(hypothetical_parts(), rate)
            observed = tuple(
                routh_right_half_plane_count(inverse_bilinear_polynomial(values))
                for values in (exact, rounded(exact, 32), rounded(exact, 64))
            )
            self.assertEqual(observed, counts)
            print(f'Independent inverse-BLT/Routh Fs={rate}: exact/f32/f64 RHP counts={observed}')

    def test_192k_float32_transfer_is_coprime_and_has_nonzero_formal_dc(self):
        numerator, denominator = coefficients(hypothetical_parts(), 192000)
        b32, a32 = rounded(numerator, 32), rounded(denominator, 32)
        # These arrays are also ascending q=z^-1 coefficients. A degree-zero
        # rational GCD establishes no finite pole-zero cancellation in this case.
        self.assertEqual(polynomial_gcd_degree(b32, a32), 0)
        self.assertEqual(sum(numerator), 0)
        self.assertEqual(sum(b32), Q(1, 33554432))
        self.assertEqual(sum(a32), Q(-5, 67108864))
        self.assertEqual(sum(b32) / sum(a32), Q('-0.4'))
        print('192k float32: GCD degree 0; formal H(z=1)=-0.4, not a stable steady-state claim')

    def test_192k_real_pole_bracket(self):
        _, exact = coefficients(hypothetical_parts(), 192000)
        a32 = rounded(exact, 32)
        low, high = Q(1), Q(2)
        self.assertLess(polynomial_at_z(a32, low), 0)
        self.assertGreater(polynomial_at_z(a32, high), 0)
        for _ in range(80):
            middle = (low + high) / 2
            if polynomial_at_z(a32, middle) < 0:
                low = middle
            else:
                high = middle
        self.assertGreater(low, 1)
        self.assertLess(polynomial_at_z(a32, low), 0)
        self.assertGreater(polynomial_at_z(a32, high), 0)
        self.assertEqual(high - low, Q(1, 2**80))
        print(f'192k real pole bracket midpoint {float((low+high)/2):.17g}; width 2^-80')

    def test_exact_single_rounding_matches_stored_f32_coefficients(self):
        checked = 0
        for rate in (10000, 11111, 44100, 48000, 96000, 192000):
            numerator, denominator = coefficients(hypothetical_parts(), rate)
            for values in (numerator, denominator):
                for value, stored in zip(values, rounded(values, 32)):
                    self.assertEqual(exact_nearest_f32(value), stored)
                    checked += 1
        self.assertEqual(checked, 84)
        print('84 exact nearest-even float32 checks pass; no double-rounding discrepancy')


if __name__ == '__main__':
    unittest.main(verbosity=2)
