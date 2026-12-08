# Changelog: executor

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Interrupt lines with a waiter kept in a mask, so `poll()` does not scan every line; `armed_timers()`.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
