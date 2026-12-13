"""Offline, bounded SOS ordering/scaling experiment; no runtime dependency.

Search three-section permutations and exact power-of-two gain redistributions.
Use measured tone/state and transient peaks, constrain numerator magnitude and
reject candidate underflow. Scores describe this finite calibration set only.
"""
import cmath
from dataclasses import dataclass
from functools import lru_cache
from fractions import Fraction
import itertools
import math
import unittest


@dataclass(frozen=True)
class Conditioning:
    order: tuple
    exponents: tuple
    before: tuple
    after: tuple
    numerator_before: float
    numerator_after: float


def calibration(rate):
    return (
        [1.]+[0.]*255,
        [1.]*256,
        [(-1.)**i for i in range(256)],
        [((i*73+19)%257-128)/256 for i in range(256)],
        [.7*math.sin(2*math.pi*50*i/rate)+.3*math.sin(2*math.pi*1000*i/rate) for i in range(256)],
    )


def time_peaks(rows, samples):
    states = [[0.,0.] for _ in rows]
    peaks = [0.]*len(rows)
    for value in samples:
        for i, ((b0,b1,b2,a1,a2),state) in enumerate(zip(rows,states)):
            output = b0*value+state[0]
            first = (b1*value-a1*output)+state[1]
            second = b2*value-a2*output
            if not all(math.isfinite(x) for x in (output,first,second)):
                return (math.inf,)*len(rows)
            state[:] = first,second
            peaks[i] = max(peaks[i],abs(output),abs(first),abs(second))
            value = output
    return tuple(peaks)


def tone_peaks(rows, rate):
    # Include DC/Nyquist, logarithmic low-frequency points and linear-band points.
    frequencies = [0.,.5]+[10**(-6+i*5.69/95) for i in range(96)]+[i/64 for i in range(1,32)]
    frequencies += [30/rate,1000/rate]
    peaks = [0.]*len(rows)
    for frequency in frequencies:
        q = cmath.exp(-2j*math.pi*frequency)
        prefix = 1.+0j
        for i,(b0,b1,b2,a1,a2) in enumerate(rows):
            response = (b0+b1*q+b2*q*q)/(1+a1*q+a2*q*q)
            try:
                magnitudes = (abs(prefix*response),abs(prefix*(response-b0)),abs(prefix*(b2-a2*response)))
            except OverflowError:
                return (math.inf,)*len(rows)
            if not all(math.isfinite(x) for x in magnitudes):
                return (math.inf,)*len(rows)
            # State-after-sample magnitudes for a unit-amplitude complex tone.
            peaks[i] = max(peaks[i],*magnitudes)
            prefix *= response
    return tuple(peaks)


def metrics(rows, rate):
    return (tone_peaks(rows,rate),)+tuple(time_peaks(rows,x) for x in calibration(rate))


@lru_cache(maxsize=256)
def choose_layout(rows, rate):
    """Immutable binary64 rows/rate key; at most 6*17^2 candidate layouts."""
    if len(rows)!=3: raise ValueError('This bounded research search expects three sections')
    if not math.isfinite(rate) or rate<=0: raise ValueError('rate must be finite and positive')
    for row in rows:
        if len(row)!=5 or not all(math.isfinite(x) for x in row):
            raise ValueError('five finite coefficients required per section')
        # Exact stored-binary64 Jury inequalities; Python integer ratios avoid
        # cancellation at the unit-circle boundary in this offline helper.
        a1,a2 = map(Fraction,row[3:])
        if not (-1<a2<1 and abs(a1)<1+a2):
            raise ValueError('strictly stable stored denominator required')
    baseline = metrics(rows,rate)
    before = tuple(max(x) for x in baseline)
    if not all(math.isfinite(x) for x in before): raise ValueError('nonfinite calibration metric')
    numerator_before = max(abs(x) for row in rows for x in row[:3])
    best = Conditioning((0,1,2),(0,0,0),before,before,numerator_before,numerator_before)
    # Every candidate must preserve each measured peak, not merely improve one
    # aggregate score while making another calibration signal worse.
    best_score = (max(before),numerator_before,0)
    for order in itertools.permutations(range(3)):
        ordered = tuple(rows[i] for i in order)
        measured = metrics(ordered,rate)
        if not all(math.isfinite(x) for signal in measured for x in signal): continue
        for k0 in range(-8,9):
            for k1 in range(-8,9):
                k2 = -k0-k1
                if abs(k2)>8: continue
                exponents = k0,k1,k2
                try:
                    scaled = [tuple(math.ldexp(x,k) for x in row[:3])+row[3:] for row,k in zip(ordered,exponents)]
                    prefixes = (k0,k0+k1,0)
                    after = tuple(max(math.ldexp(x,k) for x,k in zip(signal,prefixes)) for signal in measured)
                except OverflowError:
                    continue
                if any(not math.isfinite(y) or (x!=0 and y==0)
                       for source,target in zip(ordered,scaled) for x,y in zip(source[:3],target[:3])): continue
                if any(math.ldexp(y,-k)!=x for source,target,k in zip(ordered,scaled,exponents)
                       for x,y in zip(source[:3],target[:3])): continue
                numerator = max(abs(x) for row in scaled for x in row[:3])
                if numerator>max(8.,numerator_before): continue
                if any(x>y*(1+1e-12) for x,y in zip(after,before)): continue
                score = max(after),numerator,sum(map(abs,exponents))
                peak_better = score[0]<best_score[0]*(1-1e-12)
                peak_tied = abs(score[0]-best_score[0])<=1e-12*max(1.,best_score[0])
                if peak_better or (peak_tied and score[1:]<best_score[1:]):
                    best = Conditioning(order,exponents,before,after,numerator_before,numerator)
                    best_score = score
    return best


class ConditioningBoundaries(unittest.TestCase):
    def test_subnormal_scaling_preserves_exact_transfer_coefficients(self):
        rows = ((8.,math.ldexp(3.,-1074),0.,0.,0.),(.125,0.,0.,0.,0.),(1.,0.,0.,0.,0.))
        result = choose_layout(rows,48000.)
        def multiply(polynomial,row):
            product = [Fraction(0)]*(len(polynomial)+2)
            for i,x in enumerate(polynomial):
                for j,y in enumerate(row[:3]): product[i+j] += x*Fraction(y)
            return product
        original = conditioned = [Fraction(1)]
        for row in rows: original = multiply(original,row)
        for index,k in zip(result.order,result.exponents):
            row = tuple(math.ldexp(x,k) for x in rows[index][:3])+rows[index][3:]
            conditioned = multiply(conditioned,row)
        self.assertEqual(original,conditioned)

    def test_overflowing_candidates_do_not_abort_finite_baseline(self):
        rows = ((1e307,0.,0.,0.,0.),(1e-307,0.,0.,0.,0.),(1.,0.,0.,0.,0.))
        result = choose_layout(rows,48000.)
        self.assertTrue(all(math.isfinite(x) for x in result.after))
        self.assertTrue(all(x<=y*(1+1e-12) for x,y in zip(result.after,result.before)))

    def test_overflowing_complex_metric_rejects_only_the_candidate(self):
        rows = ((.001,0.,0.,0.,0.),(2.7181167450087147e307,0.,0.,-1.3,.8),(1.,0.,0.,0.,0.))
        self.assertTrue(all(math.isfinite(x) for signal in metrics(rows,48000.) for x in signal))
        result = choose_layout(rows,48000.)
        self.assertTrue(all(math.isfinite(x) for x in result.after))
        self.assertTrue(all(x<=y*(1+1e-12) for x,y in zip(result.after,result.before)))

    def test_every_nonfinite_coefficient_and_invalid_rate_is_rejected(self):
        identity = (1.,0.,0.,0.,0.)
        for bad in (math.nan,math.inf,-math.inf):
            for index in range(5):
                row = list(identity); row[index] = bad
                with self.assertRaises(ValueError): choose_layout((tuple(row),identity,identity),48000.)
        for rate in (0.,-1.,math.nan,math.inf):
            with self.assertRaises(ValueError): choose_layout((identity,)*3,rate)
        for row in ((1.,0.,0.,2.,0.),(1.,0.,0.,0.,1.),(1.,0.)):
            with self.assertRaises(ValueError): choose_layout((row,identity,identity),48000.)

    def test_nonfinite_intermediates_cannot_be_hidden_by_peak_reduction(self):
        rows = ((math.nan,0.,0.,0.,0.),)
        self.assertEqual(time_peaks(rows,[1.]),(math.inf,))
        self.assertEqual(tone_peaks(rows,48000.),(math.inf,))
        huge = ((1e308,0.,0.,0.,0.),)*3
        with self.assertRaises(ValueError): choose_layout(huge,48000.)
