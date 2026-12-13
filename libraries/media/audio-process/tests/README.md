# audio-process tests

The evidence behind the Verification summary in `../README.md`.

## audio_process_test

`tests/test.cpp`, seven cases: the static and optional-stage paths, a 17-section
independent gain, partition invariance, frame-atomic failure, overflowing-wet bypass,
alias rejection and caller canaries; and the source and layout compatibility
assertions.

## contour_dynamics_test

The serial-stage composition and typed-fault checks are in the seven
`contour_dynamics_test` cases (`libraries/media/contour/tests/dynamics.cpp`). The
cascade's review is `plan/reviews/2026-12-12-contour-api-code.md`.

## Mutations

This library's mutations are kept in the composition's specs, which also hold the other
audio libraries' (each entry names its file and test):

- `examples/contour-wav/api-mutations.json` (4 entries for this library),
- `examples/contour-wav/dynamics-mutations.json` (3),
- `examples/contour-wav/mutations.json` (2),
- `tools/audio-artifacts/mutations.json` (3).

Run each with `tools/mutate.py --spec <file>`. One entry of `api-mutations.json` for
`include/vtr/audio_process/serial.hpp` ("Conflicting writable stage scratch is rejected
...") no longer matches the source and needs writing again.

## Reports

The FMA, mutation and allocation-watch evidence: `research/projects/smartvektor/wav-example.md`;
the final gates, the four-profile runtime and the allocation and streaming evidence:
`research/projects/contour/api-follow-through.md`.
