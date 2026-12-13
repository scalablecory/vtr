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

## Composition

The WAV composition (`examples/contour-wav`) also compares with six committed 80-digit
time fixtures. `contour_chain_example` (`examples/chain.cpp`) is a runnable two-band
caller.

## Mutations

This library's mutations are kept in the composition's spec
`examples/contour-wav/mutations.json` (2 entries for it; `tools/mutate.py --spec
examples/contour-wav/mutations.json`).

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
