# signal-envelope

Status: experimental (0.1.0). Decision 0247 items 4 and 10.

Names: target `vtr::signal-envelope`, include `<vtr/signal_envelope/...>`, namespace
`vtr::signal_envelope`.

How loud a signal is just now, as a needle that rises and falls at its own speeds, and
below it one-pole smoothing of a power or of any signed value. Portable and header-only;
there are no audio formats, clocks or I/O in it. [USAGE.md](USAGE.md) shows it in use.

- `follower` follows the size of samples, one at a time or in blocks of several channels,
  where the loudest counts. It can hold a peak, and says its level in decibels.
- `smoothing::prepare` takes a rate and a time constant: the time to reach 1 - 1/e of a
  step. It stores the small update fraction, so that long times keep their precision.
- `evaluate` moves a power (0 or more) by one sample and returns the new state.
- `smooth` does the same for a signed value; the result lies between the old value and the
  target, up to rounding.

API: `vtr/signal_envelope/follower.hpp` (`follower`, `times`),
`vtr/signal_envelope/envelope.hpp` (`smoothing`, `power_state`, `evaluate`, `smooth`,
`error`).

Examples: `examples/envelope_first.cpp` (a level meter's needle),
`examples/envelope_needle.cpp` (stereo in blocks, and the beats in it),
`examples/envelope_beats.cpp` (beats and tempo of a drum loop),
`examples/envelope_knob.cpp` (a volume that glides), `examples/envelope_picture.cpp` (the
guide's picture).

Untrusted input: none.
Footprint gate: `signal-envelope_footprint`.

## Ownership, cancellation, allocation

Synchronous, no retained views. A `follower` holds its settings and its level; with
`envelope.hpp` alone, coefficients and states are the caller's: reset a power with
`power_state{}`. Nothing allocates, and there is nothing to cancel.

### Errors

- `follower`'s constructor throws `invalid_argument` with an `error`, since its settings
  are the program's. Its other calls cannot fail: a sample that is not finite is silence,
  counted by `replaced()`, and a block that ends inside a frame panics.
- Below it every failure is a value, and the caller's state is as it was:
  `invalid_parameter` and `unrepresentable` from `prepare`, `invalid_state`,
  `invalid_input` and `overflow` from `evaluate` and `smooth`.

## Limits and frames

- A `follower` is five numbers and a count; a power state and a coefficient are one double
  each. No coroutine frames.
- Rate and time are positive and finite; a `follower`'s time may be 0, which is at once. A
  product of 0 or infinity is refused by `prepare`, and so is a time so long that an update
  rounds to no change. A hold is at most 2^52 samples.
- A `follower`'s level below 1e-60 is 0. IEEE rounding to nearest and gradual underflow are
  assumed.

## Known hazards

- **Two levels of one sound.** `follower` follows the size of samples, `evaluate` a power:
  the caller squares the samples and joins the channels, and squaring a huge double can
  overflow.
- **A short time follows the wave.** Below the period of the lowest note, the level
  ripples with it.
- **Decibels and factors smooth differently.** `smooth` works in the unit it is given.

## Not supported

Loudness measurement (`audio-meter`), a peak between samples, times that adapt to the
signal, I/O.

## Verification

- `envelope_test` checks against independent long-double step and recurrence references,
  extreme convex updates and the invalid, tiny and rounded-freeze domains.
- `envelope_follower_test`: 63 % of the way in the times that were set, the hold, the
  loudest channel, numbers that are none, exact silence at the end.

The mutation spec is `tests/mutations.json`, with some of `envelope.hpp`'s in
`examples/contour-wav/dynamics-mutations.json`; `tests/README.md` has the evidence per
test.

## Benchmarks

`envelope_bench` (evolving power updates): 8.6 ns a sample (2026-12-16, i7-4810MQ,
linux-clang, under the measurement lock at a load of 0.99 to 1.14).
