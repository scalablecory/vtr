# gain-curve

Status: experimental (0.1.0).

Target `vtr::gain-curve`, include `<vtr/gain_curve/compression.hpp>`.

Untrusted input: none
Footprint gate: `gain-curve_footprint`

Independent memoryless dB gain computation using fmath. `compression` contains
threshold, ratio, knee width and maximum reduction. `valid` validates controls;
`reduction(config, level_db)` returns nonnegative attenuation, bounded by range.
The knee is quadratic and joins zero to linear compression. Ratio one and range
zero return zero reduction for valid finite inputs. `linear(db)` converts a
nonpositive dB gain to a linear factor in [0,1], allowing underflow to zero.

## Ownership

Synchronous pure functions; no retained views or state. The caller owns config
objects. No allocation, exceptions, coroutines, OS APIs, mutable globals or
background work. Cancellation is returning from the call.

## Limits and frames

Finite threshold, ratio at least one, nonnegative finite knee/range; a nonzero
knee must retain its half in binary64. Finite levels whose threshold difference
overflows return unrepresentable. No buffers, state or coroutine frames. Caller
selects the dB reference; this component does not imply dBFS or LUFS.
IEEE nearest rounding and gradual underflow are assumed.

## Known hazards

A gain curve is not a compressor by itself: it contains no level estimator,
attack/release smoothing, linking or protection. Time-varying gains can cause
distortion. Underflow to zero in `linear` is valid and explicit.

## Not supported

Positive expansion/makeup gain, detectors, parameter automation, I/O and limiting.

## Verification

`prepared_compression::prepare(config)` validates once and caches ratio/knee
constants; its `reduction(level_db)` checks the supplied level and returns bounded
attenuation. The existing `reduction(config,level_db)` convenience function
prepares and evaluates the same transfer. Both are checked against the independent
long-double oracle. No throughput improvement is claimed without measurements.

`gain_curve_test` covers hard/soft knee and capped transfer against independent
long-double formulas, attenuation conversion and invalid/unrepresentable domains.
Standalone example: `gain_curve_example`. Benchmark: `gain_curve_bench`.
Profile/FMA/mutation/freestanding/standalone/review results and the first quiet
benchmark baseline are tracked in the owning
[plan](../../../plan/adhoc/smartvektor-patents.md).
The 2026-12-12 first-baseline guard refused at load 15.03 (limit 1.00) on an
Intel Core i7-4810MQ; no timing was taken. Full evidence and limits:
[implementation report](../../../research/projects/contour/bass-dynamics-implementation.md).
