#!/usr/bin/env python3
"""Research-only bilinear/precision probe, NOT a shipped DSP implementation.

All parts are hypothetical. Exact rational polynomial arithmetic isolates
coefficient rounding from the analog topology. The expanded sixth-order
denominator is an intentionally questionable representation to audit, not a
proposed execution kernel. Only Python's standard library is used.
"""

import math
import struct
import unittest
from fractions import Fraction as Q

from ideal_circuit import hypothetical_parts, nodal_response


def multiply(left, right):
    result = [Q(0)] * (len(left) + len(right) - 1)
    for i, x in enumerate(left):
        for j, y in enumerate(right):
            result[i+j] += x*y
    return result


def bilinear(polynomial, k):
    """Ascending s powers -> ascending z^-1 powers, clearing (1+z^-1)^n."""
    n = len(polynomial) - 1
    result = [Q(0)] * (n + 1)
    for i, coefficient in enumerate(polynomial):
        term = [coefficient * k**i]
        for _ in range(i):
            term = multiply(term, [Q(1), Q(-1)])
        for _ in range(n-i):
            term = multiply(term, [Q(1), Q(1)])
        result = [x+y for x, y in zip(result, term)]
    return result


def coefficients(parts, sample_rate):
    """Exact expanded coefficients for the fixed-setting ideal reference."""
    p = {key: Q(value) for key, value in parts.items()}
    k = 2 * Q(sample_rate)
    rb, rt = p['P1'] + p['R10'], p['P2'] + p['R11']
    a, b = p['R3']*(p['C3']+p['C6']), (p['R6']+rt)*p['C4']
    c, d, e = p['R4']*p['C3'], p['R3']*p['C6'], rt*p['C4']
    load = p['R2']*p['C2']
    source = [Q(1), p['R7']*p['C5']+p['C1']*(rb+p['R1'])+rb*p['C5'],
              p['R7']*p['C5']*p['C1']*(rb+p['R1'])+rb*p['C5']*p['R1']*p['C1']]
    feedback = [Q(1), a+b+c, a*b+c*(d+e), c*d*e]
    denominator = multiply(multiply(bilinear(source, k), bilinear(feedback, k)),
                           bilinear([Q(1), load], k))
    scale = -rb*p['R4']*p['C1']*p['C5']*load
    numerator = multiply(multiply(bilinear([Q(0), Q(0), Q(0), scale], k),
                                  bilinear([Q(1), a], k)), bilinear([Q(1), b], k))
    # The analog numerator is degree five; denominator is degree six.
    numerator = multiply(numerator, [Q(1), Q(1)])
    divisor = denominator[0]
    return [x/divisor for x in numerator], [x/divisor for x in denominator]


def stable_schur(coefficients):
    """Exact strict Schur test for real a0*z^n + ... + an, no root estimates."""
    values = [Q(x) for x in coefficients]
    while len(values) > 1:
        first, last = values[0], values[-1]
        if abs(last) >= abs(first):
            return False
        reduced = [first*x - last*y for x, y in zip(values[:-1], reversed(values[1:]))]
        divisor = reduced[0]
        values = [x/divisor for x in reduced]
    return bool(values[0])


def rounded(values, bits):
    def convert(x):
        value = float(x)
        if bits == 32:
            value = struct.unpack('f', struct.pack('f', value))[0]
        return Q(value)
    return [convert(x) for x in values]


def response(numerator, denominator, frequency, sample_rate):
    # Deliberately conventional double polynomial evaluation for this audit.
    q = complex(math.cos(2*math.pi*frequency/sample_rate), -math.sin(2*math.pi*frequency/sample_rate))
    def evaluate(values):
        result = 0j
        for x in reversed(values):
            result = result*q + float(x)
        return result
    return evaluate(numerator) / evaluate(denominator)


class DigitalResearch(unittest.TestCase):
    def test_schur_convention_known_cases(self):
        for values in ([1], [1, 0, 0], [1, Q('-1.8'), Q('.81')], [-2, Q('3.6'), Q('-1.62')]):
            self.assertTrue(stable_schur(values))
        for values in ([1, -1], [1, 0, 1], [1, Q('-2.2'), Q('1.21')]):
            self.assertFalse(stable_schur(values))

    def test_bilinear_matches_independent_nodal_at_warped_frequency(self):
        parts = hypothetical_parts()
        worst = 0.
        # Stay away from ill-conditioned low-frequency polynomial evaluation;
        # a separate test audits the full denominator's rounding stability.
        for rate in (10000, 11111, 44100, 48000, 96000, 192000):
            numerator, denominator = coefficients(parts, rate)
            for normalized in (0.05, 0.1, 0.2, 0.3, 0.45):
                frequency = normalized*rate
                warped = rate/math.pi * math.tan(math.pi*normalized)
                expected = nodal_response(parts, warped)
                actual = response(numerator, denominator, frequency, rate)
                error = abs(actual-expected)/abs(expected)
                worst = max(worst, error)
                self.assertLess(error, 1e-7)
        print(f'30 bilinear/node comparisons; worst relative discrepancy {worst:.3g}')

    def test_exact_denominator_is_stable_before_rounding(self):
        for rate in (10000, 11111, 44100, 48000, 96000, 192000):
            _, denominator = coefficients(hypothetical_parts(), rate)
            self.assertTrue(stable_schur(denominator))

    def test_unwarped_physical_frequency_error_is_separate(self):
        # An exact BLT identity at warped frequencies is not an error budget
        # against analog behavior at the same physical frequency.
        parts, rate, frequency = hypothetical_parts(), 10000, 4000
        warped = rate/math.pi * math.tan(math.pi*frequency/rate)
        ratio = nodal_response(parts, warped) / nodal_response(parts, frequency)
        gain_error = 20*math.log10(abs(ratio))
        phase_error = math.degrees(math.atan2(ratio.imag, ratio.real))
        self.assertAlmostEqual(warped, 9796.570964279813, places=6)
        self.assertGreater(gain_error, 1)
        self.assertGreater(abs(phase_error), 5)
        print(f'Hypothetical 10k/4k BLT error at same physical Hz: {gain_error:.6f} dB, {phase_error:.6f} deg')

    def test_expanded_denominator_rounding_audit(self):
        failures = []
        for rate in (10000, 11111, 44100, 48000, 96000, 192000):
            _, denominator = coefficients(hypothetical_parts(), rate)
            flags = [stable_schur(rounded(denominator, bits)) for bits in (32, 64)]
            print(f'Expanded denominator Fs={rate}: float32 stable={flags[0]}, float64 stable={flags[1]}')
            if not flags[0]:
                failures.append(rate)
        self.assertEqual(failures, [44100, 48000, 96000, 192000])

    def test_192k_float32_has_real_pole_above_one(self):
        numerator, exact = coefficients(hypothetical_parts(), 192000)
        quantized = rounded(exact, 32)
        # Interpret as P(z)=a0*z^6+...+a6. P(1)<0, a0>0 means a
        # real root exists above one. This independently confirms the Schur
        # rejection without root estimates or frequency evaluation.
        self.assertGreater(sum(exact), 0)
        self.assertGreater(quantized[0], 0)
        self.assertLess(sum(quantized), 0)
        # Exact rational Euclidean algorithm rules out pole-zero cancellation
        # in the rounded transfer, without approximate root matching.
        left, right = quantized, rounded(numerator, 32)
        while any(right):
            remainder = list(left)
            while len(remainder) >= len(right) and any(remainder):
                shift = len(remainder) - len(right)
                factor = remainder[-1] / right[-1]
                for i, value in enumerate(right):
                    remainder[i+shift] -= factor*value
                while len(remainder) > 1 and remainder[-1] == 0:
                    remainder.pop()
            left, right = right, remainder
        self.assertEqual(len(left), 1, 'Unstable denominator root must not be canceled')
        print(f'192k P(1): exact={float(sum(exact)):.12g}, float32={float(sum(quantized)):.12g}')


if __name__ == '__main__':
    unittest.main(verbosity=2)
