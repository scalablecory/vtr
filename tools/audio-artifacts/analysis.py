"""Independent offline artifact measurements; no dependency of runtime DSP code."""
from __future__ import annotations

import math
import numpy as np
from scipy import signal
from scipy.optimize import minimize_scalar


def spectrum(samples, coherent=True):
    """Peak-amplitude DFT bins; Hann coherent-gain correction for noncoherent data."""
    x = np.asarray(samples, dtype=np.float64)
    if x.ndim != 1 or len(x) < 4 or not np.isfinite(x).all():
        raise ValueError("finite mono data with at least four samples required")
    window = np.ones(len(x)) if coherent else signal.windows.hann(len(x), sym=False)
    out = np.abs(np.fft.rfft(x * window)) * (2 / np.sum(window))
    out[0] *= .5
    if len(x) % 2 == 0:
        out[-1] *= .5
    return out


def harmonic_metrics(x, bins):
    """Known coherent product bins; report collisions instead of calling them alias."""
    x = np.asarray(x, dtype=np.float64)
    a = spectrum(x)
    n = len(x)
    fundamentals = set(int(k) for k in bins)
    if not fundamentals or any(k <= 0 or k >= n // 2 for k in fundamentals):
        raise ValueError("interior coherent fundamental bins required")
    wanted, folded = set(), set()
    keys = sorted(fundamentals)
    if len(keys) == 1:
        raw = [order * keys[0] for order in range(2, 10)]
    else:
        raw = [i * keys[0] + j * keys[1] for i in range(-5, 6) for j in range(-5, 6)
               if 2 <= abs(i) + abs(j) <= 5]
    for k in raw:
        b = abs(k) % n
        b = min(b, n - b)
        if b in fundamentals:
            continue
        (wanted if abs(k) < n / 2 else folded).add(b)
    collisions = wanted & folded
    clean_folded = folded - wanted - {0}
    clean_wanted = wanted - folded - {0}
    fundamental = math.sqrt(sum(a[k] ** 2 for k in fundamentals))
    if fundamental < 1e-30:
        return {"fundamental": fundamental, "resolved_product_ratio": 0.,
                "resolved_folded_ratio": 0., "collision_bins": len(collisions)}
    return {"fundamental": fundamental,
            "resolved_product_ratio": math.sqrt(sum(a[k] ** 2 for k in clean_wanted)) / fundamental,
            "resolved_folded_ratio": math.sqrt(sum(a[k] ** 2 for k in clean_folded)) / fundamental,
            "collision_bins": len(collisions)}


def reconstructed_peak(x, factor=16, half_length=96):
    """Finite windowed-sinc reconstruction estimate, with explicit zero-extension.

    This is not a BS.1770 conformance meter or a certified upper bound. Callers
    compare ratios/kernel lengths and inspect convergence, including edge behavior.
    """
    a = np.asarray(x, dtype=np.float64)
    if a.ndim != 1 or not len(a) or not np.isfinite(a).all():
        raise ValueError("finite nonempty mono data required")
    if factor < 2 or half_length < 8:
        raise ValueError("invalid reconstruction geometry")
    taps = signal.firwin(2 * half_length * factor + 1, 1 / factor,
                        window=("kaiser", 10.))
    up = signal.resample_poly(a, factor, 1, window=taps, padtype="constant")
    return float(max(np.max(np.abs(a)), np.max(np.abs(up))))


def fourier_peak(x, factor=32, padding_multiplier=2, region=None, with_position=False):
    """Zero-padded periodic Fourier interpolation, an independent peak estimate.

    Vary padding to check the periodic approximation of zero extension and vary
    factor to check the maximum's time grid. No finite estimate is an upper bound.
    """
    a = np.asarray(x, dtype=np.float64)
    if a.ndim != 1 or not len(a) or not np.isfinite(a).all():
        raise ValueError("finite nonempty mono data required")
    if factor < 2 or padding_multiplier < 1:
        raise ValueError("invalid Fourier reconstruction geometry")
    padding = len(a)*padding_multiplier
    start,stop = (0,len(a)) if region is None else region
    if not 0 <= start < stop <= len(a):
        raise ValueError("invalid reconstruction measurement interval")
    padded = np.pad(a, (padding, padding))
    up = signal.resample(padded, len(padded)*factor)
    inside = up[(padding+start)*factor:(padding+stop)*factor+1]
    at = int(np.argmax(np.abs(inside)))
    peak,position = float(abs(inside[at])),start+at/factor
    raw = int(np.argmax(np.abs(a[start:stop])))
    if abs(a[start+raw]) > peak:
        peak,position = float(abs(a[start+raw])),float(start+raw)
    if not with_position:return peak
    # For this periodic Fourier interpolant, |f''| <= sum(omega_k^2*A_k).
    # At an interior extremum the nearest grid sample is <=1/(2*factor)
    # away, hence a time-grid peak deficit <= bound/(8*factor^2).
    omega=2*np.pi*np.fft.rfftfreq(len(padded))
    curvature=float(np.sum(spectrum(padded)*omega*omega,dtype=np.longdouble))*(1+1e-12)
    return peak,position,curvature


def sinc_peak_reference(x, position, half_width, region=None):
    """Finite zero-extended record, direct sinc sum in long double.

    sin(pi*(t-n))=(-1)^n*sin(pi*t); reduce t about its nearest integer
    before evaluating sin, avoiding large-argument trigonometric error.
    The local maximum is independently refined around the Fourier candidate.
    """
    a = np.asarray(x, dtype=np.longdouble)
    if a.ndim!=1 or not len(a) or not np.isfinite(a).all() or not math.isfinite(position) or half_width<=0:
        raise ValueError("invalid sinc search")
    indices = np.arange(len(a), dtype=np.longdouble)
    signed = a.copy(); signed[1::2] *= -1
    pi = np.longdouble("3.141592653589793238462643383279502884")
    start,stop = (0,len(a)) if region is None else region
    if not 0<=start<=position<=stop<=len(a) or start==stop:
        raise ValueError("invalid sinc search interval")
    def value(t):
        nearest = int(round(t))
        fraction = np.longdouble(t)-nearest
        if fraction == 0:
            return float(a[nearest]) if 0 <= nearest < len(a) else 0.
        sign = -1 if nearest % 2 else 1
        terms = signed/(np.longdouble(nearest)+fraction-indices)
        return float(sign*np.sin(pi*fraction)/pi*np.sum(terms, dtype=np.longdouble))
    # Optimize a small offset rather than a large absolute frame number.
    bounds = (max(-half_width,start-position),min(half_width,stop-position))
    result = minimize_scalar(lambda offset: -abs(value(position+offset)), bounds=bounds,
                             method="bounded", options={"xatol":1e-10})
    candidates = [(abs(value(position)),position),
                  (abs(value(position+bounds[0])),position+bounds[0]),
                  (abs(value(position+bounds[1])),position+bounds[1]),
                  (abs(value(position+result.x)),position+result.x)]
    peak,at = max(candidates)
    return {"peak":peak,"at_frame":at,"success":bool(result.success)}


def converged_peak(x, absolute=1e-4, relative=1e-4, region=None):
    p1 = fourier_peak(x, 16, 1, region)
    p2 = fourier_peak(x, 16, 2, region)
    estimates = [{"factor": 16, "padding": 1, "peak": p1},
                 {"factor": 16, "padding": 2, "peak": p2}]
    padding_error = abs(p2-p1)
    previous = p2
    for factor in (32, 64, 128, 256):
        peak,position,curvature = fourier_peak(x, factor, 2, region, with_position=True)
        grid_error = abs(peak-previous)
        grid_bound=curvature/(8*factor*factor)
        estimates.append({"factor": factor, "padding": 2, "peak": peak,"time_grid_error_bound":grid_bound})
        tolerance = absolute+relative*peak
        reference = sinc_peak_reference(x,position,1/factor,region)
        agreement = abs(reference["peak"]-peak)
        if padding_error <= tolerance and grid_error <= tolerance and grid_bound<=tolerance and agreement <= tolerance and reference["success"]:
            return {"peak": reference["peak"], "padding_delta": padding_error,
                    "grid_delta": grid_error, "time_grid_error_bound":grid_bound,"method_delta":agreement,"sinc":reference,
                    "converged": True, "estimates": estimates}
        previous = peak
    return {"peak": reference["peak"], "padding_delta": padding_error, "grid_delta": grid_error,
            "time_grid_error_bound":grid_bound,"method_delta":agreement,"sinc":reference,
            "converged": False, "estimates": estimates}


def period_closure(input_samples, output_samples, start, period, pairs, absolute, input_absolute):
    x=np.asarray(input_samples,dtype=float);y=np.asarray(output_samples,dtype=float)
    available=min(pairs,start//period)
    errors=[];input_errors=[]
    for offset in range(available):
        at=start-offset*period
        errors.append(float(np.max(np.abs(y[at:at+period]-y[at-period:at]))))
        input_errors.append(float(np.max(np.abs(x[at:at+period]-x[at-period:at]))))
    return {"pairs_available":available,"output_deltas":errors,"input_deltas":input_errors,
            "locally_closed":available==pairs and max(errors)<=absolute and max(input_errors)<=input_absolute}


def summary(x):
    a = np.asarray(x, dtype=np.float64)
    if not len(a) or not np.isfinite(a).all():
        raise ValueError("finite nonempty samples required")
    wide = a.astype(np.longdouble)
    return {"sample_peak": float(np.max(np.abs(a))),
            "dc": float(np.mean(wide)),
            "rms": float(np.sqrt(np.mean(wide * wide))),
            "over_unity_samples": int(np.count_nonzero(np.abs(a) > 1))}


def linear_reference(x, coefficients):
    """Independent DF2T implementation in SciPy using the stored coefficient table."""
    b0, b1, b2, a1, a2 = coefficients
    return signal.lfilter([b0, b1, b2], [1, a1, a2], np.asarray(x, dtype=np.float64))


def db(value):
    return 20 * math.log10(max(abs(float(value)), 1e-30))
