#!/usr/bin/env python3
"""Research-only small-signal reference for US20090290728A1 Figure 3.

All supplied values are hypothetical, NOT a recovered ZO BOM or measured fit.
Ideal op-amps, AC-grounded bias, zero source/output resistance except R7,
resistive load R2. Potentiometers are represented by their used rheostat
resistances P1/P2. Only Python's standard library is needed.
Run this file to cross-check the impedance expression against independent
node equations and exercise the deductions in ../smartvektor-hardware.md.
"""

import math
import random
import unittest


def impedance_response(p, frequency, *, ignore_input_loading=False):
    """V(load)/V(source), including input-network loading and output coupling."""
    s = 2j * math.pi * frequency
    zin = p['R1'] + 1 / (s * p['C1'])
    rb = p['P1'] + p['R10']
    zsource = p['R7'] + 1 / (s * p['C5'])
    za = rb if ignore_input_loading else 1 / (1 / rb + 1 / zin)
    front = za / (zsource + za)
    rt = p['P2'] + p['R11']
    follower = (rt + 1 / (s * p['C4'])) / (p['R6'] + rt + 1 / (s * p['C4']))
    zfeedback = 1 / (s * p['C3']) + 1 / (1 / p['R3'] + s * p['C6'])
    primary = -(1 / zin) / (1 / p['R4'] + follower / zfeedback)
    load = p['R2'] / (p['R2'] + 1 / (s * p['C2']))
    return front * primary * load


def factored_response(p, frequency):
    """Same ideal circuit after cancellation, nominally sixth order.

    Research expression only: no fitted parts, digital coefficients or shipped
    high-order direct-form realization are implied.
    """
    s = 2j * math.pi * frequency
    rb, rt = p['P1'] + p['R10'], p['P2'] + p['R11']
    a = p['R3'] * (p['C3'] + p['C6'])
    b = (p['R6'] + rt) * p['C4']
    c, d, e = p['R4'] * p['C3'], p['R3'] * p['C6'], rt * p['C4']
    load_time = p['R2'] * p['C2']
    source = ((1 + s * p['R7'] * p['C5']) *
              (1 + s * p['C1'] * (rb + p['R1'])) +
              s * rb * p['C5'] * (1 + s * p['R1'] * p['C1']))
    feedback = (1 + s * a) * (1 + s * b) + s * c * (1 + s * d) * (1 + s * e)
    numerator = -rb * p['R4'] * p['C1'] * p['C5'] * load_time * s**3 * (1 + s*a) * (1 + s*b)
    return numerator / (source * feedback * (1 + s * load_time))


def solve(matrix, rhs):
    """Small complex node-equation reference with partial pivoting, research only."""
    a = [list(row) + [value] for row, value in zip(matrix, rhs)]
    n = len(a)
    for k in range(n):
        pivot = max(range(k, n), key=lambda i: abs(a[i][k]))
        a[k], a[pivot] = a[pivot], a[k]
        if not a[k][k]:
            raise ValueError('singular reference equations')
        divisor = a[k][k]
        a[k] = [x / divisor for x in a[k]]
        for i in range(n):
            if i != k:
                multiplier = a[i][k]
                a[i] = [x - multiplier * y for x, y in zip(a[i], a[k])]
    return [row[-1] for row in a]


def nodal_response(p, frequency):
    """Independently assemble KCL at individual capacitor/resistor junctions.

    Unknowns: Va after C5, Vc between C1/R1, Vd between C3/(R3||C6),
    Vp at X1+, Vt between C4/(P2+R11), Vw at X1 output, Vo at X2
    output, Vl at external load. X2- is ideal virtual AC ground.
    R5 connects two ideal voltage-source outputs; its current changes their
    supplied currents, not voltages, so it does not enter these voltage equations.
    """
    s = 2j * math.pi * frequency
    ysource = 1 / (p['R7'] + 1 / (s * p['C5']))
    yb = 1 / (p['P1'] + p['R10'])
    yt = 1 / (p['P2'] + p['R11'])
    yfeedback = 1 / p['R3'] + s * p['C6']
    rows = [[0j] * 8 for _ in range(8)]
    rows[0][0], rows[0][1] = ysource + yb + s * p['C1'], -s * p['C1']
    rows[1][0], rows[1][1] = -s * p['C1'], s * p['C1'] + 1 / p['R1']
    rows[2][1], rows[2][2], rows[2][6] = 1 / p['R1'], s * p['C3'], 1 / p['R4']
    rows[3][2], rows[3][5] = s * p['C3'] + yfeedback, -yfeedback
    rows[4][3], rows[4][4], rows[4][6] = 1 / p['R6'] + s * p['C4'], -s * p['C4'], -1 / p['R6']
    rows[5][3], rows[5][4] = -s * p['C4'], s * p['C4'] + yt
    rows[6][3], rows[6][5] = -1, 1
    rows[7][6], rows[7][7] = -s * p['C2'], s * p['C2'] + 1 / p['R2']
    return solve(rows, [ysource, 0, 0, 0, 0, 0, 0, 0])[-1]


def hypothetical_parts():
    return dict(R1=10e3, R2=32., R3=1e3, R4=100e3, R5=10e3,
                R6=10e3, R7=100., R10=100., R11=100., P1=10e3,
                P2=10e3, C1=1e-6, C2=100e-6, C3=1e-6,
                C4=1e-9, C5=1e-6, C6=100e-12)


class IdealCircuitResearch(unittest.TestCase):
    def test_closed_form_matches_full_nodal_equations(self):
        rng = random.Random(471427)
        worst = 0.
        for _ in range(200):
            p = hypothetical_parts()
            for key in p:
                p[key] *= 10 ** rng.uniform(-1, 1)
            for frequency in (0.1, 5., 20., 100., 1000., 10000., 100000.):
                reference = nodal_response(p, frequency)
                for expression in (impedance_response, factored_response):
                    relative = abs(expression(p, frequency) - reference) / max(abs(reference), 1e-100)
                    worst = max(worst, relative)
                    self.assertLess(relative, 1e-8)
        print(f'1400 node-response points; 2800 expression comparisons; worst relative discrepancy {worst:.3g}')

    def test_fixed_setting_feedback_cubic_satisfies_routh(self):
        rng = random.Random(8787598)
        for _ in range(1000):
            p = {key: value * 10**rng.uniform(-3, 3) for key, value in hypothetical_parts().items()}
            rt = p['P2'] + p['R11']
            a, b = p['R3'] * (p['C3'] + p['C6']), (p['R6'] + rt) * p['C4']
            c, d, e = p['R4'] * p['C3'], p['R3'] * p['C6'], rt * p['C4']
            # Ascending coefficients: 1, a+b+c, ab+c(d+e), cde.
            self.assertGreater(a, d)
            self.assertGreater(b, e)
            self.assertGreater((a + b + c) * (a*b + c*(d + e)), c*d*e)

    def test_omitting_front_network_loading_changes_response(self):
        p = hypothetical_parts()
        p['R7'] = 10e3
        differences = [abs(20 * math.log10(abs(impedance_response(p, f) /
                       impedance_response(p, f, ignore_input_loading=True))))
                       for f in (20., 100., 1000.)]
        self.assertGreater(max(differences), 1.)
        print(f'Hypothetical loading counterexample: {max(differences):.3f} dB discrepancy')

    def test_low_and_high_frequency_orders(self):
        p = hypothetical_parts()
        low = abs(impedance_response(p, 1e-8) / impedance_response(p, 1e-9))
        high = abs(impedance_response(p, 1e14) / impedance_response(p, 1e13))
        self.assertAlmostEqual(math.log10(low), 3., places=7)
        self.assertAlmostEqual(math.log10(high), -1., places=7)

if __name__ == '__main__':
    unittest.main(verbosity=2)
