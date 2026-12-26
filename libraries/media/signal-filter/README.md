# signal-filter

Status: experimental (0.1.0). Decision 0247 items 4 and 9.

Names: target `vtr::signal-filter`, include `<vtr/signal_filter/...>`, namespace
`vtr::signal_filter`.

Runs second-order filter sections (biquads) over any row of numbers, one sample at a time.
It knows no sample rate, frame, channel or sound format, and it designs nothing:
`filter-design` makes sections, `audio-process` runs many of them over many channels.
[USAGE.md](USAGE.md) shows it in use.

- `chain<N>` runs N sections and keeps their state: `clean(sample)`. It goes on from other
  sections with `change`, and takes a sample that is no number for silence.
- Five named coefficients, normalized (`a0` is 1), in the order of most tools; two doubles
  of state, transposed direct form II.
- `validate` refuses coefficients that are not finite or whose poles are not inside the
  unit circle.
- `advance` checks everything for each sample and commits only a finite result;
  `evaluate` is the bare arithmetic, for coefficients that were checked before.
- `record` and `project_state` carry the last two samples in and out over to new
  coefficients.
- `time_constant` says how long filters need until they sound as if they had always run.
- The arithmetic of `section.hpp` is `constexpr`.

API: `vtr/signal_filter/chain.hpp` (`chain`), `vtr/signal_filter/settling.hpp`
(`time_constant`, `settled_times`), `vtr/signal_filter/section.hpp`
(`section_coefficients`, `section_state`, `validate`, `advance`, `evaluate`, `finite`,
`section_history`, `record`, `project_state`, `section_error`).

Examples: `examples/filter_hum.cpp` (hum taken out of a WAV file),
`examples/filter_sensor.cpp` (and out of a heartbeat),
`examples/filter_steep.cpp` (two sections in a row), `examples/filter_heart.cpp` (another
filter while the signal runs), `examples/filter_switch.cpp` (the same by hand, and its
step), `examples/filter_refused.cpp` (what is refused), `examples/filter_picture.cpp` (the
guide's picture).

Untrusted input: none.
Footprint gate: `signal-filter_footprint`.

## Ownership, cancellation, allocation

A `chain` holds its sections, their state and their history (104 bytes for one section).
With `section.hpp` alone they are the caller's. The functions are synchronous and keep no
reference. Nothing allocates, and there is nothing to cancel. Two threads must not change
one chain or one state at a time.

### Errors

- `chain`'s constructor throws `invalid_argument` with a `section_error`, since the
  sections are the program's. Nothing else throws.
- `change` returns the `section_error`, and the old sections go on.
- After an error `advance` has left the state as it was. `evaluate` reports nothing: its
  result can be infinite or not a number, which `finite` tells.
- In a chain, a sample that is not finite, or a sum that overflows, is silence, counted by
  `replaced()`.

## Limits and frames

- Binary64 only: two doubles of state, five of coefficients, four of history where it is
  kept. No coroutine frames.
- IEEE rounding to nearest and gradual underflow are assumed; no floating-point mode is
  changed. `chain` sets a state below 1e-60 to zero at every 64th sample, since a processor
  is slow with the smallest numbers; the functions flush and clip nothing.

## Known hazards

- **Stable coefficients can be unstable in motion.** `validate` speaks of coefficients
  that stay as they are, not of a filter whose coefficients keep moving.
- **`evaluate` keeps what it is given.** An infinite sample stays in the state; check with
  `finite` before keeping it.
- **Projection is no fade.** `change` and `project_state` continue the history in the new
  filter; a step can still be heard. `audio::chain` fades.

## Not supported

Designing a filter from a frequency, resampling, frames and channels, scheduling a graph,
parameter ramps, limiting.

## Verification

- `signal_filter_test` compares with an independent long-double direct recurrence and
  checks the coefficient boundaries, errors, constexpr behaviour and history projection.
- `signal_filter_chain_test`: the chain against the functions, bit for bit; a change to
  the same sections changes nothing; numbers that are none leave no trace; a sound that
  dies away ends in exact silence.
- The cross-component `contour_model_test` adds 80-digit reference fixtures and
  instrumented caller-storage and transition cases.

The mutation spec is `tests/mutations.json`, with some of `section.hpp`'s in
`tests/audio-model/mutations.json` at the repository root; `tests/README.md` has the
evidence per test.

## Benchmarks

`signal_filter_bench`, with no numbers recorded yet: its first baseline needs a quiet
machine, an open item.
