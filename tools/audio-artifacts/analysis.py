"""Independent offline artifact measurements; no dependency of runtime DSP code."""
from __future__ import annotations

import math
import numpy as np
from scipy import signal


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
