# Changelog: udp

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- A usage guide, `USAGE.md`, with three tested examples (`udp_report`, `udp_answer`,
  `udp_in_place`) in place of `udp_example`. The README has the common shape.
- Known hazards (README), both older than their entry:
  - Lengths are not checked on output.
  - A zero checksum passes unnoticed.
- `write_header`: the header and checksum for a payload kept apart from it (a datagram
  sent in fragments).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/net/` (decision 0024).
- Known hazards (README): none listed.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Checksum offload.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
