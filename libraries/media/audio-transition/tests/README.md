# audio-transition tests

The evidence behind the Verification summary in `../README.md`.

## audio_transition_test

`tests/test.cpp`: endpoint and commit ordering, preserved excited histories and no-op
lifetime, warmup and bounded cancellation, busy and failed admission, count overflow,
sticky atomic publication failures, and window, budget and backpressure invariance.
Reviews found nested ownership and fault defects; the repros that failed first on them
now pass.

## audio_transition_switcher_test

`tests/audio_transition_switcher_test.cpp`, seven cases, most with filters that only make a
sample larger, so that what comes out is the fade itself: the first filters at once and later
ones faded to, wishes that wait in blocks of 1, 7 and 100 frames, a wish taken back, the
squares of both weights with equal power, strength and gain, and each refusal. A filter with
a time constant of 100 frames is heard after 700, and one that hardly settles after 480000.

## Gates and QEMU

The library gate passes on GCC, optimized Clang, ASan and UBSan, four freestanding links,
lint, dependencies, standalone and release checks. The composition smoke runs on all
four QEMU profiles.

## Mutations

`tests/mutations.json` holds the switcher's and the fade's shape. The processor's are in the
composition's spec `tools/audio-artifacts/mutations.json` (7 entries for it). Run each with
`tools/mutate.py --spec <file>`. The numerical, allocation and FMA ledger is in
`research/projects/contour/artifact-validation.md`.
