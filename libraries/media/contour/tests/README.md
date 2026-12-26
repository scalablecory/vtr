# contour tests

The evidence behind the Verification summary in `../README.md`.

## contour_test

`tests/test.cpp`, three cases, on GCC, optimized Clang and ASan: the 96-point rate and
control grid, deterministic preparation and silence, and excited stereo against
independent mono execution.

## contour_dynamics_test

`tests/dynamics.cpp`: the optional dynamic path against a long-double full-chain
oracle, exact moving-window state and output checks, cross-stage alias and allocation
tests, the serial-stage composition and its typed faults.

## contour_enhancer_test

`tests/contour_enhancer_test.cpp`, 13 cases. What the guide says of an ordinary boost, a
bass shelf and the time at which deep notes come is computed from the filters. Tones of 60
Hz, 1 kHz and the treble's pitch through a chain get the decibels that the knobs say;
`knobs_for` holds them over both ranges at ten rates; a knob turned up gives more, and
stands at its stop beyond its range. The enhancer is the four sections of `prepare`, only
louder, and the formula that finds its knobs is within 1e-8 dB of what those sections do.
`hold` turns a loud bass down and leaves a soft one and the voice. A knob turned at any
place of the sound makes no step.

## contour_enhancer_fuzz

`fuzz/contour_enhancer_fuzz.cpp`: any rate, knobs, presses and samples, against a second
chain that gets the sound in other pieces.

## Composition

The WAV composition (`examples/contour-wav`) also compares with six committed 80-digit
time fixtures. It keeps `prepare`, a cascade and a band of its own.

## Mutations

`tests/mutations.json` holds the enhancer's. The model's are in the composition's spec
`examples/contour-wav/mutations.json` (2 entries for it). Run each with `tools/mutate.py
--spec <file>`.

## Reports

- `research/projects/smartvektor/wav-example.md`: the FMA, mutation and allocation
  evidence of the static path.
- `research/projects/contour/bass-dynamics-implementation.md`: the dynamic path's
  profile, artifact, fuzz and mutation evidence.
- `research/projects/contour/api-follow-through.md`: independent relief timing, live
  target ramps, reusable serial composition, typed diagnostics, compatibility checks and
  the final validation.
- `research/projects/contour/artifact-validation.md`: calibrated whole-chain
  measurements, the tracking bypass, caller-backed structural transitions and metering,
  and the alias, onset and headroom limits. These measurements do not establish the
  owner's preferred texture.
