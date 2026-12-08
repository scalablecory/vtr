# Changelog: core

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- `intrusive_queue::remove` and `queue_hook::queued()`: the last element points at an end marker instead of null, so whether an element is queued is a field read.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Tests for the little-endian helpers.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
