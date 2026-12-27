# Changelog: random

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- New: `auto luck = random::generator::from(chance);`, which throws `io_failure` when the
  source has nothing to give, so that no generator is there without its secret.
- Changed (decision 0256): a `generator` is not copied by assignment or by value. Pass it by
  reference, `fork()` it, or say `copy()` to repeat its numbers. No caller in the tree
  copied one.
- Changed: `between(1, 6)` with two ends of one type gives that type. Ends of `int64_t` or of
  two types still give an `int64_t`. A caller that needs 64 bits from two `int`s, as for a
  time, writes `std::int64_t{1}`.
- Fixed: `between` with unsigned ends of 64 bits, which past 2^63 gave one end always or a
  number outside, and `below(names.size())`, which cut a size to 32 bits. A fraction as an
  end no longer compiles.
- New: `const auto secret = random::make_key(chance);`, which throws `io_failure` when the
  source has nothing to give. `make_key(chance, out)` with its `bool` stays.
- New: a `generator` is a uniform random bit generator, for `std::ranges::shuffle` and the
  standard's distributions.
- Known hazards, in place of "Generators are values.":
  "A generator that was moved from repeats the other's numbers."
  "What the standard makes of a generator differs."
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
