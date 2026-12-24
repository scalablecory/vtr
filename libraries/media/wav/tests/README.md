# wav tests

The evidence behind the Verification summary in `../README.md`.

## wav_test

`tests/test.cpp`, seven cases, on GCC, optimized Clang and ASan: every header split and
2,160 independently derived trailer combinations.

## Mutations

This library's mutations are kept in the composition's spec
`examples/contour-wav/mutations.json` (7 entries for it; `tools/mutate.py --spec
examples/contour-wav/mutations.json`). The fuzz, mutation and independent CLI decoding
evidence is in `research/projects/smartvektor/wav-example.md`.
