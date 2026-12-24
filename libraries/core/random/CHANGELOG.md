# Changelog: random

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- New: `predictable.hpp`. `seeded_source` says that it is predictable, and
  `refuse_predictable` stops a program that would make a key from it, unless a test wraps it
  in `predictable_on_purpose` (decision 0242).
- Known hazards (README): "A predictable source is not always noticed."
- `random::system_source` in `vtr/random/system.hpp` is one name for the source of Linux and
  of Windows, from `random-linux` and `random-windows`; `random-system` in CMake.
- `hardware_source::fill` and `seeded_source::fill` are `[[nodiscard]]`.
  Usage guide unchanged: its programs look at every answer.
- Fix: `generator::between` is even for every range. From 2^32 values on it took a
  remainder, which preferred the lower values, up to two to one, and past 2^63 values it
  overflowed. Those ranges draw other numbers from a key now; smaller ones draw the same.
  It is one function out of line, no longer a copy at each call: `hello_web` for x86-64 is
  1.8 kB smaller.
- A usage guide (`USAGE.md`) and five examples whose output is tested, in place of
  `keys.cpp`.
- Known hazards, now in the README; the code is as it was: "A key has one use."
  "A process that forks has two copies." "A range that is upside down is not refused."
- `siphash13` and `siphash13_words`: SipHash-1-3, for keying hash tables (netstack's
  4-tuple index), checked against reference vectors.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/core/` (decision 0024).
- Known hazards (README): generators are values.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- New: entropy source concept with contract suite, SipHash-2-4, keyed RFC 6528 ISN PRF.
