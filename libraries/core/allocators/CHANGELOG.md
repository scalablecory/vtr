# Changelog: allocators

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- Benchmark of `free_list_heap` at its worst (512 free blocks to walk): 4935 ns against 7 ns with few; the README says why it stays off request paths.

- `region_provider<N>`: regions from up to N separate spans, first fit in the order added (the native platform's memory map). `span_provider` gains a constexpr default constructor (empty) and `contains`.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
