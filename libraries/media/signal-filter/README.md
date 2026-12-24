# signal-filter

Status: experimental (0.1.0).

Names: target `vtr::signal-filter`, include `<vtr/signal_filter/...>`, namespace
`vtr::signal_filter`.

Runs a second-order filter section (a biquad) over any row of numbers, one sample at a
time. It knows no sample rate, frame, channel or sound format, and it designs nothing:
`filter-design` makes sections, `audio-process` runs many of them over many channels.
[USAGE.md](USAGE.md) shows it in use.

- Five named coefficients, normalized (`a0` is 1), in the order of most tools; two doubles
  of state, transposed direct form II.
- `validate` refuses coefficients that are not finite or whose poles are not inside the
  unit circle.
- `advance` checks everything for each sample and commits only a finite result;
  `evaluate` is the bare arithmetic, for coefficients that were checked before.
- `record` and `project_state` carry the last two samples in and out over to new
  coefficients.
- All of it is `constexpr`.

API: `vtr/signal_filter/section.hpp` (`section_coefficients`, `section_state`, `validate`,
`advance`, `evaluate`, `finite`, `section_history`, `record`, `project_state`,
`section_error`).

Examples: `examples/filter_first.cpp` (hum taken out of a heartbeat),
`examples/filter_steep.cpp` (two sections in a row), `examples/filter_switch.cpp`
(coefficients changed while a tone runs), `examples/filter_refused.cpp` (what is refused),
`examples/filter_picture.cpp` (the guide's picture).

Untrusted input: none.
Footprint gate: `signal-filter_footprint`.

## Ownership, cancellation, allocation

The caller owns the coefficients, the state and the optional history. The functions are
synchronous and keep no reference. Nothing allocates or throws, and there is nothing to
cancel. Two threads must not change one state at a time.

### Errors

Every failure is a `section_error` value. After one, `advance` has left the state as it
was. `evaluate` reports nothing: its result can be infinite or not a number, which
`finite` tells.

## Limits and frames

- Binary64 only: two doubles of state, five of coefficients, four of history where it is
  kept. No coroutine frames.
- IEEE rounding to nearest and gradual underflow are assumed; no floating-point mode is
  changed, and nothing is clipped or flushed to zero.

## Known hazards

- **Stable coefficients can be unstable in motion.** `validate` speaks of coefficients
  that stay as they are, not of a filter whose coefficients keep moving.
- **`evaluate` keeps what it is given.** An infinite sample stays in the state; check with
  `finite` before keeping it.
- **Projection is no fade.** `project_state` continues the history in the new filter; a
  step can still be heard.

## Not supported

Designing a filter from a frequency, resampling, frames and channels, scheduling a graph,
parameter ramps, limiting.

## Verification

`signal_filter_test` compares with an independent long-double direct recurrence and
checks the coefficient boundaries, errors, constexpr behaviour and history projection; the
cross-component `contour_model_test` adds 80-digit reference fixtures and instrumented
caller-storage and transition cases. Per-test evidence, the gates, and the cross-component
spec that holds this library's mutations are in `tests/README.md`.

## Benchmarks

`signal_filter_bench`, with no numbers recorded yet: its first baseline needs a quiet
machine, an open item.
