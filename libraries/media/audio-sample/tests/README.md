# audio-sample tests

The evidence behind the Verification summary in `../README.md`.

## sample_test

`tests/test.cpp`, six cases, on GCC, optimized Clang and ASan: every PCM16 code, and
transactional rejection checks.

## sample_sound_test

`tests/audio_sample_sound_test.cpp`, 15 cases: `decoder` in pieces of every size and in
every format; the mean and the power of the dithered error along a slow ramp, against the
quarter of a step squared that the theory gives; that neighbours in the noise are not
correlated; that a sound which fits keeps its bits; the units, against `long double`
logarithms; `noexcept` for all of it.

## Mutations

`tests/mutations.json` has those of the new headers. Five of `convert.hpp` are in the
composition's spec, `examples/contour-wav/mutations.json` (`tools/mutate.py --spec FILE`
runs either). The fuzz, mutation and composition evidence is
in `research/projects/smartvektor/wav-example.md`.
