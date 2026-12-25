# signal-filter tests

The evidence behind the Verification summary in `../README.md`.

## signal_filter_test

`tests/section_test.cpp`, ten cases: an independent long-double direct recurrence,
stored-coefficient boundaries, errors, constexpr behaviour, history projection and how long
filters need to settle.
GCC, optimized Clang, ASan and UBSan, and FMA-enabled probes pass.

## signal_filter_chain_test

`tests/signal_filter_chain_test.cpp`, 9 cases: `chain` against `evaluate` by hand, bit for
bit; a change to the same sections; a change against `project_state`; samples that are no
numbers and sums that overflow; sections that are not stable; the exact silence after a
sound; `noexcept` for all of it.

## contour_model_test

The cross-component `contour_model_test` (`tests/audio-model/` at the repository root)
adds 80-digit reference fixtures and 27 instrumented caller-storage and transition cases.

## Gates

The component gate passes the host build, four freestanding link builds, standalone
tests, dependency and release checks and the selected example footprint gate.

## Mutations

Those of `chain.hpp` are in `tests/mutations.json`. Fourteen cross-component mutations, each killed, are in `tests/audio-model/mutations.json`
at the repository root (`tools/mutate.py --spec tests/audio-model/mutations.json`; 3
entries mutate this library): the section recurrence, projection and exact
stored-coefficient stability among them. The independent review and numerical
conditioning evidence are linked from `research/projects/smartvektor/code-refactor.md`.

## Benchmark

`signal_filter_bench` measures prepared arithmetic and checked advance. No numbers are
recorded yet: `tools/perf/lock.py` waits for a load below 1 and no active builders, and
the attempts so far found the machine busy. Smoke runs establish execution only; no
throughput or real-time claim is made from shared-machine timings.
