#!/usr/bin/env python3
"""Software-only numerical tests; not a recovered ZO or deployed DSP library.

Run with tools/reference/python (pinned mpmath, decision 0034). The oracle is an
80-digit expanded recurrence built from exact rational BLT coefficients. The
candidate uses independently factored pole/zero sections and rounded arithmetic.
All circuit values and control excursions are hypothetical.
"""

import argparse
import contextlib
import io
import itertools
import math
import random
import struct
import unittest
from pathlib import Path

import mpmath as mp

from digital_probe import coefficients, stable_schur, rounded
from ideal_circuit import hypothetical_parts, nodal_response
from conditioning import choose_layout, calibration, time_peaks

RATES = (10000, 11111.25, 44100, 48000, 96000, 192000)


def high(value):
    if hasattr(value, 'numerator') and hasattr(value, 'denominator'):
        return mp.mpf(value.numerator) / value.denominator
    numerator, denominator = float(value).as_integer_ratio()
    return mp.mpf(numerator) / denominator


def roots(ascending):
    """Small companion eigensystem, offline reference work only."""
    degree = len(ascending)-1
    matrix = mp.matrix(degree)
    for i in range(degree-1):
        matrix[i, i+1] = 1
    for i in range(degree):
        matrix[degree-1, i] = -ascending[i]/ascending[-1]
    return mp.eig(matrix, left=False, right=False)


def sections(parts, rate, *, conditioning=True):
    """Offline 80-digit factorization; no runtime polynomial solver proposed."""
    with mp.workdps(80):
        p = {key: high(value) for key, value in parts.items()}
        rb, rt = p['P1']+p['R10'], p['P2']+p['R11']
        a, b = p['R3']*(p['C3']+p['C6']), (p['R6']+rt)*p['C4']
        c, d, e = p['R4']*p['C3'], p['R3']*p['C6'], rt*p['C4']
        load, k = p['R2']*p['C2'], 2*high(rate)
        source = [mp.mpf(1), p['R7']*p['C5']+p['C1']*(rb+p['R1'])+rb*p['C5'],
                  p['R7']*p['C5']*p['C1']*(rb+p['R1'])+rb*p['C5']*p['R1']*p['C1']]
        feedback = [mp.mpf(1), a+b+c, a*b+c*(d+e), c*d*e]
        analog_poles = roots(source) + roots(feedback) + [-1/load]
        poles = [(k+x)/(k-x) for x in analog_poles]
        zeros = [mp.mpf(1)]*3 + [(k-1/a)/(k+1/a), (k-1/b)/(k+1/b), mp.mpf(-1)]
        gain = (-rb*p['R4']*p['C1']*p['C5']*load*k**3*(1+k*a)*(1+k*b) /
                (mp.polyval(list(reversed(source)), k)*mp.polyval(list(reversed(feedback)), k)*(1+k*load)))
        pairs = []
        pending = list(poles)
        while pending:
            pole = max(pending, key=abs)
            pending.remove(pole)
            if abs(mp.im(pole)) > mp.mpf('1e-55'):
                partner = min(pending, key=lambda x: abs(x-mp.conj(pole)))
                if abs(partner-mp.conj(pole)) > mp.mpf('1e-50'):
                    raise ValueError('unpaired complex pole')
            else:
                pole = mp.re(pole)
                reals = [x for x in pending if abs(mp.im(x)) < mp.mpf('1e-55')]
                partner = min(reals, key=lambda x: abs(x-pole))
            pending.remove(partner)
            pairs.append((pole, partner))
        result = []
        for x, y in pairs:
            candidates = list(itertools.combinations(range(len(zeros)), 2))
            i, j = min(candidates, key=lambda ij: min(abs(x-zeros[ij[0]])+abs(y-zeros[ij[1]]),
                                                     abs(y-zeros[ij[0]])+abs(x-zeros[ij[1]])))
            z1, z2 = zeros[i], zeros[j]
            zeros.pop(j)
            zeros.pop(i)
            values = [1, -(z1+z2), z1*z2, -(x+y), x*y]
            if any(abs(mp.im(v)) > mp.mpf('1e-50') for v in values):
                raise ValueError('nonreal section')
            result.append([mp.re(v) for v in values])
        result.reverse()  # fastest pole pair first; evaluate internal peaks separately.
        result[0][:3] = [x*gain for x in result[0][:3]]
        if conditioning:
            layout = choose_layout(tuple(tuple(float(x) for x in row) for row in result),float(rate))
            result = [[mp.ldexp(x,k) for x in result[i][:3]]+result[i][3:]
                      for i,k in zip(layout.order,layout.exponents)]
        return result


def f32(x):
    return struct.unpack('f', struct.pack('f', float(x)))[0]


class Cascade:
    """Test-only DF2T model with explicitly rounded operations and retained state."""
    def __init__(self, sos, bits=64):
        self.cast = float if bits == 64 else f32
        self.sos = [[self.cast(x) for x in row] for row in sos]
        self.state = [[0., 0.] for _ in sos]
        self.peak = 0.

    def step(self, value):
        r = self.cast
        for (b0, b1, b2, a1, a2), state in zip(self.sos, self.state):
            output = r(r(b0*value)+state[0])
            first = r(r(r(b1*value)-r(a1*output))+state[1])
            second = r(r(b2*value)-r(a2*output))
            state[:] = first, second
            self.peak = max(self.peak, abs(output), abs(first), abs(second))
            value = output
        return value

    def process(self, samples):
        """Scalar block wrapper for numerical partition tests, not the chain API."""
        return [self.step(x) for x in samples]


def oracle(parts, rate, samples):
    with mp.workdps(80):
        numerator, denominator = coefficients(parts, rate)
        b, a = [high(x) for x in numerator], [high(x) for x in denominator]
        delay = [mp.mpf(0)]*6
        result = []
        for value in samples:
            x = high(value)
            y = b[0]*x+delay[0]
            delay = [b[i+1]*x-a[i+1]*y+(delay[i+1] if i<5 else 0) for i in range(6)]
            result.append(float(y))
        return result


def stimulus(count=128):
    return [1.] + [((i*73+19) % 257-128)/256 for i in range(1, count)]


def emit_cpp():
    print('// Generated by tools/reference/python research/projects/smartvektor/time_domain.py --emit-cpp')
    print('// mpmath 1.2.1, 80 decimal digits. Hypothetical circuit; test-only data.\n// clang-format off')
    print('#pragma once\n#include <array>\n#include <vtr/signal_filter/section.hpp>\nnamespace zo_test_data {')
    print('struct fixture { double rate; std::array<vtr::signal_filter::section_coefficients,3> sos; std::array<double,128> expected; };')
    print('inline constexpr std::array<fixture,6> fixtures{{')
    for rate in RATES:
        sos = sections(hypothetical_parts(), rate)
        values = oracle(hypothetical_parts(), rate, stimulus())
        print('fixture{'+float(rate).hex()+', {{')
        for row in sos:
            print('  {'+', '.join(float(x).hex() for x in row)+'},')
        print('}}, {{')
        for i in range(0, len(values), 4):
            print('  '+', '.join(x.hex() for x in values[i:i+4])+',')
        print('}}},')
    print('}};\n} // namespace zo_test_data')


class TimeDomainResearch(unittest.TestCase):
    def test_conditioning_preserves_transfer_and_measured_headroom(self):
        changed = 0
        best_ratio = 1.
        for rate in RATES:
            for p1,p2 in ((100.,100.),(10000.,10000.),(100000.,100000.)):
                parts=hypothetical_parts();parts.update(P1=p1,P2=p2)
                original=sections(parts,rate,conditioning=False)
                conditioned=sections(parts,rate)
                # Ordering/numerator scaling must preserve every stored pole
                # polynomial, hence its exact stored-coefficient Jury margins.
                self.assertEqual(sorted(tuple(float(x) for x in row[3:]) for row in original),
                                 sorted(tuple(float(x) for x in row[3:]) for row in conditioned))
                layout=choose_layout(tuple(tuple(float(x) for x in row) for row in original),float(rate))
                changed += layout.order!=(0,1,2) or layout.exponents!=(0,0,0)
                best_ratio=min(best_ratio,max(layout.after)/max(layout.before))
                for before,after in zip(layout.before,layout.after): self.assertLessEqual(after,before*(1+1e-12))
                for samples in calibration(rate):
                    before=max(time_peaks([[float(x) for x in row] for row in original],samples))
                    after=max(time_peaks([[float(x) for x in row] for row in conditioned],samples))
                    self.assertLessEqual(after,before*(1+2e-12))
                with mp.workdps(80):
                    for f in (30.,1000.,.4*rate):
                        q=mp.exp(-2j*mp.pi*f/high(rate))
                        def response(rows):
                            value=mp.mpf(1)
                            for b0,b1,b2,a1,a2 in rows:value*=(b0+b1*q+b2*q*q)/(1+a1*q+a2*q*q)
                            return value
                        self.assertLess(abs(response(conditioned)-response(original)),mp.mpf('1e-60')*max(1,abs(response(original))))
        self.assertGreater(changed,0)
        print(f'Conditioned layouts: {changed}/18 changed; best measured peak ratio {best_ratio:.6g}')

    def test_sections_match_independent_node_response(self):
        worst = 0.
        for rate in RATES:
            sos = sections(hypothetical_parts(), rate)
            for f in (1., 30., 1000., .4*rate):
                with mp.workdps(80):
                    q = mp.exp(-2j*mp.pi*high(f)/high(rate))
                    response = mp.mpf(1)
                    for b0, b1, b2, a1, a2 in sos:
                        response *= (b0+b1*q+b2*q*q)/(1+a1*q+a2*q*q)
                    warped = rate/math.pi*math.tan(math.pi*f/rate)
                    expected = nodal_response(hypothetical_parts(), warped)
                    error = abs(complex(response)-expected)/abs(expected)
                    worst = max(worst, error)
                    self.assertLess(error, 1e-10)
        print(f'Section/node response: 24 points, worst relative error {worst:.3g}')

    def test_double_sections_against_80_digit_expanded_time_oracle(self):
        worst = 0.
        parts_sets = [hypothetical_parts()]
        for p1, p2 in ((100.,100.), (100000.,100.), (100.,100000.), (100000.,100000.)):
            p = hypothetical_parts(); p.update(P1=p1, P2=p2); parts_sets.append(p)
        for rate in RATES:
            for parts in parts_sets:
                values = stimulus(512)
                reference = oracle(parts, rate, values)
                candidate = Cascade(sections(parts, rate))
                actual = [candidate.step(x) for x in values]
                scale = max(map(abs, reference))
                error = max(abs(x-y) for x,y in zip(actual,reference))/scale
                worst = max(worst, error)
                self.assertLess(error, 2e-8)
        print(f'80-digit time oracle: 30 cases x512 samples, worst peak-normalized error {worst:.3g}')

    def test_seeded_component_stability_sweep(self):
        rng = random.Random(20090290728)
        unstable32, tested = 0, 0
        for _ in range(24):
            parts = {k:v*10**rng.uniform(-1,1) for k,v in hypothetical_parts().items()}
            for rate in (10000, 48000, 192000):
                sos = sections(parts, rate)
                for row in sos:
                    denominator = [1, row[3], row[4]]
                    self.assertTrue(stable_schur(rounded(denominator,64)))
                    unstable32 += not stable_schur(rounded(denominator,32))
                    tested += 1
        print(f'Section stability sweep: {tested} sections, binary32 non-strict-stable={unstable32}, binary64=0')
        self.assertGreater(unstable32,0)

    def test_impulse_decay_at_every_reference_rate(self):
        worst = 0.
        for rate in RATES:
            candidate = Cascade(sections(hypothetical_parts(),rate))
            peak = late = 0.
            for i in range(int(2*rate)):
                value = abs(candidate.step(1. if i == 0 else 0.))
                peak = max(peak,value)
                if i >= int(1.9*rate): late = max(late,value)
            ratio = late/peak
            worst = max(worst,ratio)
            self.assertLess(ratio,1e-6)
        print(f'Baseline impulse decay at 1.9–2 seconds: worst late/peak {worst:.3g}')

    def test_float32_subnormal_state_can_retain_a_limit_cycle(self):
        # A separate stable first-order example isolates arithmetic from the
        # six-pole circuit. Do not infer a ZO noise spectrum from this example.
        sos = [[1,0,0,-.99,0]]
        narrow, wide = Cascade(sos,32), Cascade(sos,64)
        narrow.step(f32(1e-38)); wide.step(f32(1e-38))
        for _ in range(20000):
            a, b = narrow.step(0.),wide.step(0.)
        self.assertGreater(a,0.)
        self.assertEqual(f32(b),0.)
        self.assertEqual(narrow.step(0.),a)
        print(f'First-order float32-state limit-cycle example: {a:.3g} output units; wide-state float32 output=0')

    def test_scalar_block_partitions_empty_calls_and_long_silence(self):
        values = stimulus(2048)+[0.]*50000
        sos = sections(hypothetical_parts(),192000)
        baseline = Cascade(sos)
        expected = [baseline.step(x) for x in values]
        candidate, position = Cascade(sos), 0
        actual = []
        rng = random.Random(471427)
        while position < len(values):
            # Empty calls must not evolve state; partition boundaries are inert.
            snapshot = [row[:] for row in candidate.state]
            self.assertEqual(candidate.process([]), [])
            self.assertEqual(snapshot, candidate.state)
            count = min(rng.randrange(1,513), len(values)-position)
            actual.extend(candidate.process(values[position:position+count]))
            position += count
        self.assertEqual(actual,expected)
        self.assertTrue(all(math.isfinite(x) for x in actual))
        self.assertLess(max(map(abs,actual[-1024:])), 1e-3)
        fresh = Cascade(sos)
        self.assertTrue(all(fresh.step(0.) == 0. for _ in range(10000)))

    def test_float32_io_and_power_of_two_linearity(self):
        worst = 0.
        for rate in RATES:
            values = [f32(x*1e-12) for x in stimulus(1024)]
            reference = oracle(hypothetical_parts(),rate,values)
            first, second = Cascade(sections(hypothetical_parts(),rate)), Cascade(sections(hypothetical_parts(),rate))
            actual = [f32(first.step(x)) for x in values]
            doubled = [f32(second.step(2*x)) for x in values]
            self.assertEqual([2*x for x in actual], doubled)
            error = math.sqrt(sum((x-y)**2 for x,y in zip(actual,reference))/sum(x*x for x in reference))
            worst = max(worst,error)
            self.assertLess(error,1e-7)
        print(f'Float32 IO at -240dB amplitude: worst relative RMS error {worst:.3g}')

    def test_stable_frozen_filters_can_have_unstable_switching(self):
        # Counterexample to accepting arbitrary modulation from endpoint poles.
        for a1 in (-1.8, 0., 1.8): self.assertTrue(stable_schur([1,a1,.81]))
        previous, older = 1., 0.
        for i in range(200):
            value = -(-1.8 if i%2 else 1.8)*previous-.81*older
            older, previous = previous,value
        self.assertGreater(abs(previous),1e50)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--emit-cpp', action='store_true')
    parser.add_argument('--verify-cpp', type=Path)
    parser.add_argument('--negative-empty-control', action='store_true')
    args, remaining = parser.parse_known_args()
    if args.negative_empty_control:
        original = Cascade.process
        def wrong_empty_call(self, samples):
            result = original(self,samples)
            if not samples: self.step(0.)
            return result
        Cascade.process = wrong_empty_call
        suite = unittest.TestSuite([TimeDomainResearch('test_scalar_block_partitions_empty_calls_and_long_silence')])
        result = unittest.TextTestRunner(stream=io.StringIO()).run(suite)
        if len(result.failures)!=1 or result.errors:
            raise SystemExit('Empty-block negative control failed to detect injected state advance')
        print('Empty-block negative control: injected state advance detected')
    elif args.verify_cpp:
        output=io.StringIO()
        with contextlib.redirect_stdout(output): emit_cpp()
        if output.getvalue()!=args.verify_cpp.read_text():
            raise SystemExit('reference fixture mismatch')
        print('Reference fixture regeneration: exact match')
    elif args.emit_cpp: emit_cpp()
    else: unittest.main(argv=[__file__]+remaining,verbosity=2)
