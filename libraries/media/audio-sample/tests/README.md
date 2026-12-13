# audio-sample tests

The evidence behind the Verification summary in `../README.md`.

## sample_test

`tests/test.cpp`, five cases, on GCC, optimized Clang and ASan: every PCM16 code, and
transactional rejection checks.

## Mutations

This library's mutations are kept in the composition's spec
`examples/contour-wav/mutations.json` (4 entries for it; `tools/mutate.py --spec
examples/contour-wav/mutations.json`). The fuzz, mutation and composition evidence is
in `research/projects/smartvektor/wav-example.md`.
