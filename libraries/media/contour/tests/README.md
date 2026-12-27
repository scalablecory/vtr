# contour tests

The evidence behind the Verification summary in `../README.md`.

## contour_test

`tests/test.cpp`, 12 cases, on GCC, optimized Clang and ASan.

- The measured curves: `tests/zo2_measured.inc` holds 426 points of six curves of one
  ZO2 2.3 (`research/projects/smartvektor/zo_trace.py` read them from the published
  pictures). The steps 2 to 32 are on the knob; the filters are 0.16 dB from them at most,
  at 44.1, 48, 96 and 192 kHz, against 1 kHz. The points can be replaced by better ones: the
  test reads whatever the file holds.
- Samples against `tests/contour_reference.hpp`, which
  `research/projects/smartvektor/contour_reference.py` writes with 100 digits from the
  impedances of the circuit and not from the formulas here: six rates, six settings, the
  first and the last 8 of 6000 samples, 2.2e-11 apart at most.
- 401 places of the bass knob with 5 of the treble knob at seven rates: each section is
  stable, and 1 kHz stays where it was. A knob at 0 changes nothing, and just above 0 next to
  nothing. More of the knob is more at each pitch, in one hill whose top goes down.
- The treble at seven rates: its top at 1 is as high as the bass at 1 within 0.05 dB, 50
  equal turns raise it by equal steps within 0.01 dB, and its pitch never goes down. More
  of it is more at each pitch up to 20 kHz, or less by under 0.01 dB for a turn. With it
  at five places the bass, below 640 Hz, is 0.19 dB from its own curve at most.
- Stops, refusals, silence, repeated preparation, and stereo against mono.

## contour_dynamics_test

`tests/dynamics.cpp`: the optional dynamic path against a long-double full-chain
oracle, exact moving-window state and output checks, cross-stage alias and allocation
tests, the serial-stage composition and its typed faults.

## contour_enhancer_test

`tests/contour_enhancer_test.cpp`, 11 cases, on tones through a chain. The three named
settings; the same samples as the three filters of `prepare`; both knobs at 0, bit for
bit; `room` against the highest pitch at three rates, and a full-scale tone at the top of
`red` that ends at full scale. Both knobs turned through 0 and 0.2 while a tone plays: no
step between two samples is larger than the tone's own. What the guide says of an ordinary
boost, of half the strength, and of the time at which deep notes come, and the README of
the phase.

## contour_moving_test

`tests/contour_moving_test.cpp`, 19 cases. A movement of 0 against `enhancer`, bit for
bit, and a bass of 0 against the sound itself. Where the knob goes as a blow rings, for
both ends, half the way, soft passages and after silence. That the filter shrinks for
every place of the knob at each rate, with its coefficients as they are rounded; the knob
thrown about; how little the moving adds above a held low note, with the gliding and
against the steps alone. `room` against tones. `with_less` at each setting: the room that
is left, within 0.02 dB, or up to 1.5 dB less with bass and treble together; and in
`with_room`, where the knob goes on moving while the effect gives way. Two channels,
blocks of any size, no numbers and refusals. The samples against
`tests/moving_reference.hpp`, the program that was chosen by ear, written down in its own
form.

## contour_enhancer_fuzz

`fuzz/contour_enhancer_fuzz.cpp`: any rate, knobs, presses and samples, against a second
chain that gets the sound in other pieces.

## contour_moving_fuzz

`fuzz/contour_moving_fuzz.cpp`: the same for `moving`, its third knob included.

## Composition

The WAV composition (`examples/contour-wav`) uses `prepare`, a cascade and a band of its own:
its tests compare its coefficients with `prepare`'s, and its samples with a second
implementation in `long double`.

## Mutations

`tests/mutations.json`. Run it with `tools/mutate.py --spec <file>`.

## Reports

- `research/projects/smartvektor-hardware.md`: the measured curves, and the fit.
- `research/projects/contour/bass-dynamics-implementation.md`: the dynamic path's
  profile, artifact, fuzz and mutation evidence.
- `research/projects/contour/api-follow-through.md`: independent relief timing, live
  target ramps, reusable serial composition, typed diagnostics and compatibility checks.
- `research/projects/contour/artifact-validation.md`: calibrated whole-chain
  measurements, the tracking bypass, caller-backed structural transitions and metering,
  and the alias, onset and headroom limits.
