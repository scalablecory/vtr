# contour

Status: experimental (0.1.0).

Names: target `vtr::contour`, include `<vtr/contour/...>`, namespace `vtr::contour`.

The project's audio enhancement engine: a bass and a treble boost around an untouched
middle, prepared as filter sections for `audio-process`, and a band of `audio-dynamics` to
hold the bass back if you choose it. It is inspired by DigiZoid's SmartVektor patents and
the ZO product line (Paul Berg), and it is no measurement or copy of either.
[USAGE.md](USAGE.md) shows it in use.

- `prepare(rate, controls)`: four sections, each stable by itself, of the loaded
  input, feedback and output-coupling network of the patent's Figure 3 (orders 2, 2, 1 and
  1); its inverted polarity is compensated, so that dry and wet add.
- `controls`: `bass` and `treble` from 0 to 1, linear in the resistance of the two
  rheostats (100 to 100000 ohms, with 100 more in series). The default is the research
  fixture's 10 kOhm for each.
- `dynamics.hpp`, only if included: `dynamics_stage`, which runs a caller's
  `audio_dynamics::processor` after the sections, and `dynamic_cascade`, which selects it.
- Without it there is no state or code of the dynamics: `contour_static_no_dynamics`
  checks the first example for that.

API: `vtr/contour/model.hpp` (`controls`, `prepare`, `error`), `vtr/contour/dynamics.hpp`
(`dynamics_stage`, `dynamic_cascade`).

Examples: `examples/contour_first.cpp` (a band before and after, as a WAV),
`examples/contour_knobs.cpp` (the two knobs in numbers), `examples/contour_hold.cpp` (a
bass that holds itself back), `examples/contour_two.cpp` (two bands, in stereo),
`examples/contour_refused.cpp` (what is refused), `examples/contour_picture.cpp` (the
guide's picture).

Untrusted input: none.
Footprint gate: `contour_footprint`.

## Ownership, cancellation, allocation

`prepare` returns the sections by value and keeps no reference. A `dynamics_stage` borrows
the processor that you bound; it, its plan and its storage outlive the cascade's binding.
The calls are synchronous: nothing allocates or throws, and there is nothing to cancel.

### Errors

Every failure is a value: `invalid_rate`, `invalid_control` or `unrepresentable` from
`prepare`. When a cascade reports `stage_failure`, the processor's `last_fault` has the
channel, the group and the cause.

## Limits and frames

- A rate of 10000 to 192000 frames a second, fractions allowed; four sections, always. No
  coroutine frames.
- Further sections of your own are appended by the caller; `audio-process` sets no limit.
- IEEE rounding to nearest and gradual underflow are assumed.

## Known hazards

- **The middle comes out 20 dB softer.** The network attenuates; the caller makes it up
  with the cascade's gain, and a boosted bass can then exceed full scale.
- **`treble` works backwards.** It is a resistance: 0 gives the most treble, 1 nearly
  none.
- **The parts are assumed.** Component values are the research's hypothesis, and the
  bilinear transform bends the highest octave; nothing here says how a ZO sounds.

## Not supported

Knobs that move while it runs (`audio-transition` fades between two settings), the
original's texture or nonlinearity, resampling, device and file I/O, automatic loudness.

## Verification

`contour_test` covers the rate and control grid, deterministic preparation and silence,
and stereo against independent mono execution; `contour_dynamics_test` checks the
dynamic path against a long-double full-chain oracle, with moving-window, alias and
allocation tests. The WAV composition compares with committed 80-digit fixtures. Per-test
evidence, the reports with the measurements, and the composition spec that holds this
library's mutations are in `tests/README.md`.

## Benchmarks

`contour_bench`, with no numbers recorded yet: its first baseline needs a quiet machine.
