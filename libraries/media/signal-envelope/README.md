# signal-envelope

Status: experimental (0.1.0).

Names: target `vtr::signal-envelope`, include `<vtr/signal_envelope/...>`, namespace
`vtr::signal_envelope`.

One-pole smoothing, sample by sample, of a power estimate and of any signed value.
Portable, header-only pure functions; there are no audio formats, channels, clocks or I/O
in it. [USAGE.md](USAGE.md) shows it in use.

- `smoothing::prepare` takes a rate and a time constant: the time to reach 1 - 1/e of a
  step. It stores the small update fraction, so that long times keep their precision.
- `evaluate` moves a power (0 or more) by one sample and returns the new state.
- `smooth` does the same for a signed value; the result lies between the old value and the
  target, up to rounding.

API: `vtr/signal_envelope/envelope.hpp` (`smoothing`, `power_state`, `evaluate`, `smooth`,
`error`).

Examples: `examples/envelope_first.cpp` (a level meter's needle),
`examples/envelope_beats.cpp` (beats and tempo of a drum loop),
`examples/envelope_knob.cpp` (a volume that glides), `examples/envelope_picture.cpp` (the
guide's picture).

Untrusted input: none.
Footprint gate: `signal-envelope_footprint`.

## Ownership, cancellation, allocation

Synchronous, no retained views. Coefficients and states are the caller's: reset a power
with `power_state{}`. Nothing allocates or throws, and there is nothing to cancel.

### Errors

Every failure is a value, and the caller's state is as it was: `invalid_parameter` and
`unrepresentable` from `prepare`, `invalid_state`, `invalid_input` and `overflow` from
`evaluate` and `smooth`.

## Limits and frames

- One double for a power state, one for a coefficient. No coroutine frames.
- Rate and time are positive and finite. A product of 0 or infinity is refused, and so is
  a time so long that an update rounds to no change; a time far below one sample follows
  at once.
- IEEE rounding to nearest and gradual underflow are assumed.

## Known hazards

- **The input is power.** The caller squares the samples and joins the channels; squaring
  a huge double can overflow.
- **A short time follows the wave.** Below the period of the lowest note, the estimate
  ripples with it.
- **Decibels and factors smooth differently.** `smooth` works in the unit it is given.

## Not supported

Audio squaring, channel linking, peak hold, automatic timing, input history
storage, I/O and loudness measurement.

## Verification

`envelope_test` checks against independent long-double step and recurrence references,
extreme convex updates and the invalid, tiny and rounded-freeze domains. Per-test evidence
and the composition spec that holds this library's mutations are in `tests/README.md`.

## Benchmarks

`envelope_bench` (evolving power updates): 8.6 ns a sample (2026-12-16, i7-4810MQ,
linux-clang, under the measurement lock at a load of 0.99 to 1.14).
