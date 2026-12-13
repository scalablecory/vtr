# audio-meter tests

The evidence behind the Verification summary in `../README.md`.

## audio_meter_test

`tests/test.cpp`: long-double references across float32 maximum and subnormal values,
cancellation, independent stereo counts, atomic bad-channel rejection, corrupted state,
aliasing, counter exhaustion, reset and a failed rebind. A review found contradictory
caller-state validation; the test that failed first on it now passes.

## Gates

The library gate passes on GCC, optimized Clang, ASan and UBSan, four freestanding links,
lint, dependencies, standalone and release checks.

## Mutations

This library's mutations are kept in the composition's spec
`tools/audio-artifacts/mutations.json` (2 entries for it; `tools/mutate.py --spec
tools/audio-artifacts/mutations.json`). The allocation, FMA, WAV observer and CLI
evidence is in `research/projects/contour/artifact-validation.md`.
