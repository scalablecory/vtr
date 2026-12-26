# contour

Status: experimental (0.1.0).

Names: target `vtr::contour`, include `<vtr/contour/...>`, namespace `vtr::contour`.

The project's audio enhancement engine: a bass boost whose top slides deeper as it is
turned up, a treble boost, and an untouched middle between them, as an effect for
`audio`'s chains or as filter sections for `audio-process`. The circuit is from the
application of a patent of Paul G. Berg, now expired, which was behind DigiZoid's ZO
headphone amplifiers; its parts are assumed, and this is no measurement or copy of a
product. A band of `audio-dynamics` that holds the bass back is our own addition.
[USAGE.md](USAGE.md) shows it in use.

- `enhancer`: two knobs in decibels, at 60 Hz and at 16 kHz against 1 kHz, that turn while
  it plays, and `hold` for a bass that is loud already. The middle stays as loud as it was.
- `range(rate)`: how far the two knobs go at a sample rate.
- `filters_for(rate, enhancer)`: the four filters of an `enhancer` without its chain, the
  middle as loud as it was; a chain's `turned<enhancer>()` says how far `hold` has the
  bass down now.
- `prepare(rate, controls)`: four sections, each stable by itself, of the loaded
  input, feedback and output-coupling network of the patent's Figure 3 (orders 2, 2, 1 and
  1); its inverted polarity is compensated, so that dry and wet add.
- `controls`: `bass` and `treble` from 0 to 1, linear in the resistance of the two
  rheostats (100 to 100000 ohms, with 100 more in series). The default is the research
  fixture's 10 kOhm for each. `knobs_for` finds them for decibels.
- `dynamics.hpp`, only if included: `dynamics_stage`, which runs a caller's
  `audio_dynamics::processor` after the sections, and `dynamic_cascade`, which selects it.
- Without `enhancer` and the stage there is no state or code of the dynamics:
  `contour_static_no_dynamics` checks an example for that.

API: `vtr/contour/enhancer.hpp` (`enhancer`, `filters_for`, `held_bass`, `range`,
`knob_ranges`, `knobs_for`, `treble_hz`), `vtr/contour/model.hpp` (`controls`, `prepare`,
`error`), `vtr/contour/dynamics.hpp` (`dynamics_stage`, `dynamic_cascade`).

Examples: `examples/contour_first.cpp` (a file made better),
`examples/contour_listen.cpp` (settings to hear, as a WAV), `examples/contour_knobs.cpp`
(the two knobs in numbers), `examples/contour_hold.cpp` (a bass that holds itself back),
`examples/contour_two.cpp` (two bands, in stereo), `examples/contour_parts.cpp` (only the
filters), `examples/contour_refused.cpp` (what is refused), `examples/contour_picture.cpp`
(the guide's picture).

Untrusted input: samples; fuzzed by `contour_enhancer_fuzz`.
Footprint gate: `contour_footprint`.

## Ownership, cancellation, allocation

An `enhancer` is a description. What runs for it is in the chain that has it: 2448 bytes for
one in stereo on a 64-bit machine. `prepare` returns the sections by value and keeps no
reference. A `dynamics_stage` borrows the processor that you bound; it, its plan and its
storage outlive the cascade's binding. The calls are synchronous: nothing allocates or
throws, and there is nothing to cancel.

On the audio thread, `set` for an enhancer looks for the two resistances with at most 72
trials for each knob, by the circuit's formula, and then designs the four filters once:
about 0.01 ms on a desktop computer. A block of 1 ms has room for that before every block,
even with several enhancers.

### Errors

Every failure is a value: `invalid_rate`, `invalid_control` or `unrepresentable` from
`prepare`, and the first two from `range` and `knobs_for`. In a chain they are `audio`'s: a
`refusal` that names the enhancer and the rates that it takes. When a cascade reports
`stage_failure`, the processor's `last_fault` has the channel, the group and the cause.

## Limits and frames

- A rate of 10000 to 192000 frames a second, fractions allowed; four sections, always. No
  coroutine frames.
- The treble is measured at 16 kHz, and at two fifths of the rate where that is less. The
  bass goes from -11.7 to +5.5 dB; the treble from +0.5 dB to between 2.5 dB (at 10000) and
  8.8 dB (at 40000), 6.4 dB at 48000. A knob beyond that stands at its end.
- `hold` is a band at 60 Hz with a q of 0.7 that turns what is over -25 dB down 3 to 1, 6 dB
  at most.
- Further sections of your own are appended by the caller; `audio-process` sets no limit.
- IEEE rounding to nearest and gradual underflow are assumed.

## Known hazards

- **The middle comes out 20 dB softer.** With `prepare`, not with `enhancer`: the network
  attenuates; the caller makes it up with the cascade's gain.
- **`treble` works backwards.** With `prepare`, not with `enhancer`: it is a resistance, 0
  gives the most treble, 1 nearly none.
- **A boosted bass can exceed full scale.** Nothing is cut; leave it some room.
- **The parts are assumed.** Component values are the research's hypothesis, and the
  bilinear transform bends the highest octave; nothing here says how a ZO sounds, and the
  two knobs and `hold` await the owner's ears.

## Not supported

A `hold` that follows how loud the song is, the original's texture or nonlinearity,
resampling, device and file I/O.

## Verification

`contour_enhancer_test` measures the two knobs on tones over their ranges at every rate, a
knob that turns while it plays, `hold` and what `turned` says of it. `contour_test` covers
the rate and control grid, deterministic preparation and silence, and stereo against
independent mono execution; `contour_dynamics_test` checks the dynamic path against a
long-double full-chain oracle, with moving-window, alias and allocation tests. The WAV
composition compares with committed 80-digit fixtures. The mutation spec is
`tests/mutations.json`; `tests/README.md` has the per-test evidence, the reports and the
composition spec that holds the model's mutations.

## Benchmarks

`contour_bench` on an AMD Ryzen 9 5950X under WSL2 (2026-12-25, linux-clang,
`tools/bench/collect.py --runs 5`, under the measurement lock, 1-minute load 0.82 to
1.23):

| | time |
|---|---|
| both knobs turned | 7.6 µs |
| 1 ms of stereo at 48 kHz | 0.90 µs |
| the same, both knobs turned before each block | 8.6 µs |

So a block of 1 ms with both knobs turned before it takes 0.9% of its time.
