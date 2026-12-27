# audio-process tests

The evidence behind the Verification summary in `../README.md`.

## audio_process_test

`tests/test.cpp`, ten cases: the static and optional-stage paths, a 17-section
independent gain, partition invariance, frame-atomic failure, overflowing-wet bypass,
alias rejection and caller canaries, the sizes of a `workspace`; and the pay-for-use assertions (the stage-free
cascade and its `progress` hold no stage fields).

## contour_dynamics_test

The serial-stage composition and typed-fault checks are in the seven
`contour_dynamics_test` cases (`libraries/media/contour/tests/dynamics.cpp`). The
cascade's review is `plan/reviews/2026-12-12-contour-api-code.md`.

## Mutations

The examples' mutations are in `tests/mutations.json`. The library's are kept in the
composition's specs, which also hold the other audio libraries' (each entry names its
file and test):

- `examples/contour-wav/api-mutations.json` (4 entries for this library),
- `examples/contour-wav/dynamics-mutations.json` (3),
- `examples/contour-wav/mutations.json` (2),
- `tools/audio-artifacts/mutations.json` (3),
- `libraries/media/audio-transition/tests/mutations.json` (2, for `workspace`).

Run each with `tools/mutate.py --spec <file>`.

## Reports

The FMA, mutation and allocation-watch evidence:
`research/projects/smartvektor/wav-example.md`; the final gates, the four-profile runtime
and the allocation and streaming evidence:
`research/projects/contour/api-follow-through.md`.
