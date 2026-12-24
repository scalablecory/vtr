# gain-curve

Status: experimental (0.1.0).

Names: target `vtr::gain-curve`, include `<vtr/gain_curve/...>`, namespace
`vtr::gain_curve`.

The transfer curve of a downward compressor: the decibels to take off at a level.
Portable, header-only pure functions. It is not a compressor by itself: it measures no
level and smooths no gain (`audio-dynamics` does both around it). [USAGE.md](USAGE.md)
shows it in use.

- Threshold, ratio, knee width and the most reduction, checked once by `prepare`.
- A quadratic knee that joins the two straight parts in value and slope; 0 is a hard knee.
- Ratio 1 or range 0 reduces nothing.
- `linear` turns a gain of 0 dB or less into a factor from 0 to 1.

API: `vtr/gain_curve/compression.hpp` (`compression`, `valid`, `prepared_compression`,
`reduction`, `linear`, `error`).

Examples: `examples/curve_first.cpp` (three settings in numbers),
`examples/curve_voice.cpp` (a voice evened out, block by block),
`examples/curve_refused.cpp` (what is refused), `examples/curve_picture.cpp` (the guide's
picture).

Untrusted input: none.
Footprint gate: `gain-curve_footprint`.

## Ownership, cancellation, allocation

Synchronous pure functions without state; the caller owns the settings. Nothing allocates
or throws, and there is nothing to cancel.

### Errors

Every failure is a value: `invalid_parameter` for a setting outside its domain,
`invalid_input` for a level that is not finite or a positive gain, `unrepresentable` when
level minus threshold overflows.

## Limits and frames

- A finite threshold, a ratio of at least 1, a finite knee and range of at least 0; a knee
  whose half is 0 in binary64 is refused.
- The caller chooses what 0 dB is; the curve implies neither dBFS nor LUFS.
- No coroutine frames. IEEE rounding to nearest and gradual underflow are assumed.

## Known hazards

- **A gain that changes distorts.** The curve has no attack or release: smooth the gain
  before applying it.
- **A cut can be total.** `linear` gives 0 for a gain far enough down, and that is a valid
  result.

## Not supported

Expansion and makeup gain, level detectors, changing settings while running, limiting to a
peak, I/O.

## Verification

`gain_curve_test` checks the hard and soft knee and the capped transfer, through both
`prepared_compression` and the one-shot `reduction`, against independent long-double
formulas, with attenuation conversion and the invalid domains. Per-test evidence and the
composition spec that holds this library's mutations are in `tests/README.md`.

## Benchmarks

`gain_curve_bench`: 2.2 ns an operation (2026-12-16, i7-4810MQ, linux-clang, under the
measurement lock at a load of 0.99 to 1.14).
