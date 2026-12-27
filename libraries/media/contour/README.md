# contour

Status: experimental (0.1.0).

Names: target `vtr::contour`, include `<vtr/contour/...>`, namespace `vtr::contour`.

A bass enhancer whose boost slides to deeper notes as it is turned up, while the voices
stay as loud as they were, and a treble knob; as an effect for `audio`'s chains or as
filter sections for `audio-process`. It is inspired by SmartVektor, Paul G. Berg's
circuit, and by the headphone amplifier that DigiZoid sold with it, the ZO: the bass has
the frequency response that was measured on one ZO2 2.3. It is no emulation of that
amplifier, whose distortion and whose behavior at other levels nobody measured here.
[USAGE.md](USAGE.md) shows it in use.

- `enhancer`: `bass` and `treble`, each from 0 to 1, turned while it plays. At 0 a knob
  changes nothing.
- `yellow`, `orange` and `red`: three settings of it, `bass` at 0.6, 0.8 and 1.
- `moving`, only if `moving.hpp` is included: the same with a third knob, `movement`, from
  -1 to 1. The bass knob then moves by itself with each blow of the bass: above 0 a blow
  gets deeper as it rings, below 0 it is deepest as it hits. At 0 it is `enhancer`, bit
  for bit.
- `room(enhancer)`, `room(moving)`: how far to turn the sound down before it, so that no
  steady tone goes over full scale. `room_for_any_movement(moving)` is one answer for
  wherever `movement` stands. With it Contour is an effect for `audio`'s `with_room`,
  which turns the sound down by itself, by as much as each song needs if you like.
- `with_less(setting, less)`: the setting whose room is smaller by that much, for a way
  that takes from the bass when it needs room (`gives_way`). The movement goes back first.
- `movement_filter`: the filter that moves, alone, to run before the three of `prepare`;
  its `place()` is where the knob is. `moved_to` and `deepest_place` give a display the
  curve there.
- `prepare(rate, controls)`: the three filters alone, for a cascade, and for
  `filter-design`'s `response_db`, which gives a display its curve.
- `dynamics.hpp`, only if included: `dynamics_stage`, which runs a caller's
  `audio_dynamics::processor` after the sections, and `dynamic_cascade`, which selects it.
- Without the stage there is no state or code of the dynamics:
  `contour_static_no_dynamics` checks an example for that.

API: `vtr/contour/enhancer.hpp` (`enhancer`, `yellow`, `orange`, `red`, `room`,
`with_less`), `vtr/contour/moving.hpp` (`moving`, `room_for_any_movement`,
`movement_filter`, `moved_to`, `deepest_place`), `vtr/contour/model.hpp` (`controls`,
`prepare`, `error`), `vtr/contour/dynamics.hpp` (`dynamics_stage`, `dynamic_cascade`).

Examples: `examples/contour_first.cpp` (a file made better),
`examples/contour_listen.cpp` (settings to hear, as a WAV), `examples/contour_knobs.cpp`
(the bass knob in numbers), `examples/contour_movement.cpp` (the knob that moves by
itself), `examples/contour_two.cpp` (two bands that hold back, in
stereo), `examples/contour_parts.cpp` (only the filters), `examples/contour_refused.cpp`
(what is refused), `examples/contour_picture.cpp` (the guide's picture).

Untrusted input: samples; fuzzed by `contour_enhancer_fuzz` and `contour_moving_fuzz`.
Footprint gate: `contour_footprint`.

### The circuit

`prepare` is Figure 3 of the application US20090290728A1 without its output capacitor,
transformed bilinearly, with the inverting amplifier's polarity undone. The bass knob is a
resistance at the input: 510 ohms and 32 equal steps of 312.5. A step doubles with each
fifth of the knob, so 0.2, 0.4, 0.6, 0.8 and 1 are the steps 2, 4, 8, 16 and 32, on which
the unit was measured. Below 0.2 the plain sound is mixed in, until at 0 it is alone.

The measured curves fix ratios and products of the parts, not the parts: the ones here are
standard values near the best fit (`research/projects/smartvektor/zo_fit.py`), and no
statement about what the unit has inside.

### The treble

The unit has no treble knob. The hill here is of our own design, as high as the bass at
its strongest, where the patent's Figure 15 ends at 4.4 dB; from that figure it has the
top that goes from 7 to 17 kHz as the knob turns. It is one section of its own, so the
bass keeps its curve: with the treble at 1 it is 0.2 dB lower against 1 kHz at most.
Equal turns raise the top by equal steps, 1.5 dB for each tenth.

The top of the strongest setting is at the edge of what people hear. Against 1 kHz it
gives, with the bass at 0:

| rate | 5 kHz | 8 kHz | 10 kHz | 12 kHz | 17 kHz |
|---|---|---|---|---|---|
| 44.1 kHz | 3.1 | 6.2 | 8.4 | 10.5 | 14.9 dB |
| 48 kHz | 3.1 | 6.3 | 8.4 | 10.6 | 14.9 dB |
| 96 kHz | 3.2 | 6.6 | 8.9 | 11.2 | 14.9 dB |
| 192 kHz | 3.2 | 6.7 | 9.0 | 11.4 | 14.9 dB |

### The movement

The unit's knob stands still; this is of our own design (decision 0263). One filter more
runs in front of the three, for the whole sound. It gives what the circuit gives at the
place of now, over what it gives at rest, so the voices stay as loud. What the loudest
channel has below 120 Hz moves it, and all channels get the same. The knob goes up to 0.7
turns beyond `bass`, and to 1.5 at most.

The filter's coefficients glide from frame to frame, and it is stable however fast the
knob is thrown about: a test has the proof's numbers at each rate.

### What the patent says of time and gain

- **"Time offset".** The circuit shifts deep notes in time by itself: with `red`, a steady
  20 Hz comes out 2.6 ms early, 40 Hz 1.1 ms late, 60 Hz 1.4 ms late and 100 Hz 1.15 ms
  late, and nothing is added for it. That is computed from the circuit; the unit's own
  phase was not measured.
- **"Threshold gain" of the damping, and "non-linear dynamic gain".** In the patent's
  figures these follow from the fixed parts and from where the knob stands: how much more
  a pitch gets for a turn of the knob is not in proportion to the turn, and it differs
  from pitch to pitch. Nothing in the circuit listens to how loud the music is, and
  `enhancer` does not either.

## Files

- `include/vtr/contour/enhancer.hpp`: the effect, its three settings, `room` and
  `with_less`.
- `include/vtr/contour/moving.hpp`: the effect whose bass knob moves, its `room` and
  `with_less`, and `movement_filter`; `detail/running_moving.hpp` is what a chain runs.
- `include/vtr/contour/model.hpp`: the circuit and the treble: `prepare`.
- `include/vtr/contour/dynamics.hpp`: a stage of `audio-dynamics` behind the sections.

## Ownership, cancellation, allocation

An `enhancer` is a description. What runs for it is in the chain that has it: 656 bytes
for a chain with only this effect in stereo, on a 64-bit machine, and 1160 with a
`moving`. `prepare` returns the sections by value and keeps no reference. A
`dynamics_stage` borrows the processor that you bound; it, its plan and its storage
outlive the cascade's binding. The calls are synchronous: nothing allocates or throws, and
there is nothing to cancel.

On the audio thread, `set` for an enhancer designs the three filters once. `room` tries
499 pitches by a formula: call it when a knob has turned, not for each block. The same
holds for a `moving`. `with_less` calls `room` about ten times. When its `bass` is turned,
the movement rests until the three filters have settled.

All filters compute in binary64. On a target without it in hardware (Cortex-M33, M0+) each
operation is a call. Counted from the code, `enhancer` takes about 27 for each sample, and
`moving` about 30 more, 7 for each frame and one square root; every 1/8 ms it moves the
knob, with an exponential, logarithms and a square root. A program with `enhancer` pays
nothing for that.

### Errors

Every failure is a value: `invalid_rate`, `invalid_control` or `unrepresentable` from
`prepare`. In a chain they are `audio`'s: a `refusal` that names the enhancer and the
rates that it takes. `room` of a knob that is no number is 0 dB, and the chain refuses
that setting. When a dynamic cascade reports `stage_failure`, the processor's `last_fault`
has the channel, the group and the cause.

## Limits and frames

- A rate of 10000 to 192000 frames a second, fractions allowed; three sections, always. No
  coroutine frames.
- `bass` gives up to 14.9 dB, at 23 Hz; `treble` as much, at 17 kHz. Below 42,500 frames
  a second the treble's top stands at 0.4 of the rate, as high as ever. A knob beyond 0 or
  1 stands at its end.
- `room` is for steady tones: 8.6 dB for `yellow`, 12.0 for `orange`, 14.9 for `red`, and
  14.9 for the treble alone at 1. The worst signal that can be constructed needs 13.8,
  16.8 and 19.4 dB, and 17.2 for the treble. With both knobs at 1, `room` is 14.7 dB and
  the worst signal needs 23.4.
- `room` with a movement of 1 is 17.6, 18.5 and 18.5 dB for the same three, and with -1
  18.6, 19.5 and 19.5, 1 dB of it for the steady tones that ring while the knob closes up.
  The worst signal for a knob that moves is not known. Two loud pieces of songs, played
  with every setting of `bass` and `movement`, needed 13.9 and 14.9 dB.
- The movement goes its whole way down to a peak of about -48 dB; music at -88 dB does not
  move it.
- Further sections of your own are appended by the caller; `audio-process` sets no limit.
- IEEE rounding to nearest and gradual underflow are assumed.

## Known hazards

- **A boosted bass can exceed full scale**, and so can a boosted treble. Nothing is cut or
  turned down here; `audio::with_room(...)` around the enhancer does it. Two loud songs,
  whose own peaks were at -0.2 and -0.3 dB, went over by 8.0 and 7.6 dB with `yellow`,
  10.7 and 10.3 dB with `orange`, and 12.7 and 12.2 dB with `red`.
- **`strength` is not the bass knob.** A chain's `set_strength` mixes the plain sound in;
  the hill gets lower and stays where it stands.

## Not supported

A limiter and room made by listening to the music (`audio` has both), a bass that is held
back when it is loud (`audio`'s `hold_back` behind the enhancer does it), the amplifier's
distortion, device and file I/O.

## Verification

`contour_test` (12 cases) compares the filters at four rates with the measured points of
the steps 2 to 32 (0.16 dB apart at most), and their samples with a reference of 100
digits made from the circuit's impedances
(`research/projects/smartvektor/contour_reference.py`); both knobs at 401 and 5 places at
seven rates have stable filters, and more of a knob is more at each pitch. The treble gets
as high as the bass, in even steps, and leaves the bass on its curve.
`contour_enhancer_test` (11 cases) measures the enhancer in a chain: the three settings,
`room`, both knobs turned through 0 and 0.2 without a click, and what the guide says of an
ordinary boost and of time. `contour_moving_test` (19 cases) has the movement: 0 bit for
bit, the way of the knob at each setting and rate, its stability, clicks, `room`,
`with_less` alone and in `audio`'s `with_room`, stereo,
blocks of any size, soft and strange sounds, and the program that was chosen by ear.
`contour_dynamics_test` checks the dynamic path against a
long-double full-chain oracle, with moving-window, alias and allocation tests. The
mutation spec is `tests/mutations.json`; `tests/README.md` has the rest.

## Benchmarks

`contour_bench` on an AMD Ryzen 9 5950X under WSL2 (2026-12-26, linux-clang,
`tools/bench/collect.py --runs 5`, under the measurement lock, 1-minute load 0.98 to
0.99):

| | time |
|---|---|
| `prepare` alone | 0.45 µs |
| both knobs turned | 0.48 µs |
| 1 ms of stereo at 48 kHz | 0.73 µs |
| the same, both knobs turned before each block | 1.26 µs |

So a block of 1 ms with both knobs turned before it takes 0.13% of its time.

`moving`, on the same machine the same day (`--runs 3`, 1-minute load 0.68 to 0.83):

| 1 ms of a drum in stereo at 48 kHz | time |
|---|---|
| without `moving` | 0.73 µs |
| `moving`, with a movement of 0 | 0.82 µs |
| `moving`, with a movement of 1 | 2.19 µs |
