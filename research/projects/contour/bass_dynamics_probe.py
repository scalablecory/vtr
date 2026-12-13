"""Analytic/numerical design probes, not a production dynamics processor.

Run: python3 research/projects/contour/bass_dynamics_probe.py
No audio files, third-party dependencies or subjective quality claims.
"""
import cmath
import json
import math
import sys


RATES = (10000., 11111.25, 44100., 48000., 96000., 192000.)


def basis(kind, frequency, center, rate):
    # Evaluate the prewarped bilinear image of each analog reference basis.
    r = math.tan(math.pi * frequency / rate) / math.tan(math.pi * center / rate)
    if kind == 'lp1':
        return 1 / (1 + 1j * r)
    if kind == 'bp2':
        numerator = 1j * r / .7
        return numerator / (1 - r * r + numerator)
    if kind == 'lp2':
        return 1 / (1 - r * r + 1j * math.sqrt(2) * r)
    raise ValueError(kind)


def frozen_gain_probe():
    checked, worst_error = 0, 0.
    counterexample = {'boost_db': 0.}
    for rate in RATES:
        high = min(20000., .49 * rate)
        for i in range(1025):
            frequency = 20 * (high / 20) ** (i / 1024)
            for kind in ('lp1', 'bp2'):
                b = basis(kind, frequency, 120, rate)
                for gain in (.25, .5, 1.):
                    h = abs(1 + (gain - 1) * b)
                    worst_error = max(worst_error, gain - h, h - 1)
                    checked += 1
            # Negative control: a generic two-pole lowpass is NOT interchangeable.
            magnitude = abs(1 - .5 * basis('lp2', frequency, 120, rate))
            db = 20 * math.log10(magnitude)
            if db > counterexample['boost_db']:
                counterexample = {'boost_db': db, 'frequency_hz': frequency,
                                  'rate_hz': rate, 'band_gain': .5}
    if worst_error > 64 * sys.float_info.epsilon:
        raise RuntimeError('proposed frozen-gain magnitude bound failed')
    if counterexample['boost_db'] <= .5:
        raise RuntimeError('negative-control phase overshoot was not detected')
    return {'checked': checked, 'max_bound_error': worst_error,
            'generic_lp2_counterexample': counterexample}


def ripple_db(frequency, tau, rate):
    # Squaring a sinusoid produces DC plus a component at twice its frequency.
    one_minus = -math.expm1(-1 / (tau * rate))
    alpha = 1 - one_minus
    ripple_fraction = one_minus / math.sqrt(
        one_minus * one_minus + 4 * alpha * math.sin(2 * math.pi * frequency / rate) ** 2)
    return 10 * math.log10((1 + ripple_fraction) / (1 - ripple_fraction))


def numeric_ripple():
    rate, frequency, tau = 48000, 40, .005
    one_minus = -math.expm1(-1 / (tau * rate))
    power, low, high = 0., math.inf, 0.
    for n in range(rate):
        x = math.sin(2 * math.pi * frequency * n / rate)
        power += one_minus * (x * x - power)
        if n >= rate // 2:
            low, high = min(low, power), max(high, power)
    observed = 10 * math.log10(high / low)
    predicted = ripple_db(frequency, tau, rate)
    if abs(observed - predicted) > 1e-4:
        raise RuntimeError('time-domain power follower disagrees with analytic ripple')
    # Independent transfer-function evaluation checks the stabilized expression.
    alpha = 1 - one_minus
    harmonic = one_minus / (1 - alpha * cmath.exp(-4j * math.pi * frequency / rate))
    direct = 10 * math.log10((1 + abs(harmonic)) / (1 - abs(harmonic)))
    if abs(predicted - direct) > 1e-10:
        raise RuntimeError('independent complex response disagrees with analytic ripple')
    return {'predicted_db': predicted, 'observed_db': observed,
            'absolute_error_db': abs(predicted - observed)}


def main():
    frequencies, taus = (20, 40, 80, 160), (.005, .02, .08, .15)
    table = [{'tone_hz': f, 'tau_ms': t * 1000, 'ripple_db': ripple_db(f, t, 48000)}
             for f in frequencies for t in taus]
    variation = max(max(ripple_db(f, t, r) for r in RATES) -
                    min(ripple_db(f, t, r) for r in RATES)
                    for f in frequencies for t in taus)
    recovery = [{'tau_ms': t * 1000, 'gain_db_after_5ms': -6 * math.exp(-.005 / t)}
                for t in (.005, .015, .05)]
    print(json.dumps({'frozen_gain': frozen_gain_probe(),
                      'power_follower_ripple_at_48k': table,
                      'maximum_ripple_variation_across_rates_db': variation,
                      'time_domain_crosscheck': numeric_ripple(),
                      'recovery_from_minus_6db': recovery}, indent=2))


if __name__ == '__main__':
    main()
