# audio-transition tests

The evidence behind the Verification summary in `../README.md`.

## audio_transition_test

`tests/test.cpp`: endpoint and commit ordering, preserved excited histories and no-op
lifetime, warmup and bounded cancellation, busy and failed admission, count overflow,
sticky atomic publication failures, and window, budget and backpressure invariance.
Reviews found nested ownership and fault defects; the repros that failed first on them
now pass.

## Gates and QEMU

The library gate passes on GCC, optimized Clang, ASan and UBSan, four freestanding links,
lint, dependencies, standalone and release checks. The composition smoke runs on all
four QEMU profiles.

## Mutations

This library's mutations are kept in the composition's spec
`tools/audio-artifacts/mutations.json` (7 entries for it; `tools/mutate.py --spec
tools/audio-artifacts/mutations.json`). The numerical, allocation and FMA ledger is in
`research/projects/contour/artifact-validation.md`.
