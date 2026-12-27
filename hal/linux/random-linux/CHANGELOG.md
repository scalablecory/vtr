# Changelog: random-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The guide's program makes its generator with `random::generator::from`, which throws when
  Linux refuses. The guide's grade is shippable.
- `random::system_source` in `vtr/random/system.hpp`: the name that this source shares with
  `random-windows` (decision 0242).
- `getrandom_source::fill` is `[[nodiscard]]`: after a dropped `false` the buffer is not
  random.
  Usage guide unchanged: its programs look at the answer.
- A usage guide (`USAGE.md`), and an example that makes passwords.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `hal/linux/` (decision 0025).
- Known hazards (README): early boot may block.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- New: `getrandom` entropy source.
