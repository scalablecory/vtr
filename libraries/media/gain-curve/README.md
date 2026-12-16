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

`gain_curve_test` checks the hard and soft knee and the capped transfer, through both
`prepared_compression` and the one-shot `reduction`, against independent long-double
formulas, with attenuation conversion and the invalid domains. Example
`gain_curve_example`; benchmark `gain_curve_bench`, 2.2 ns an operation (2026-12-16,
i7-4810MQ, linux-clang, under the lock at load 0.99 to 1.14). Per-test evidence and the composition spec that
holds this library's mutations are in `tests/README.md`.
