# Changelog: pci

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Breaking (decision 0039): `bar::base` is a `bus_addr`. `host_bridge` holds up to four
  bus-to-physical memory windows and translates a BAR range through them, or refuses it;
  `host_bridge::identity()` is a PC's. Depends on `core`.
- `ecam_access`: configuration through a mapped ECAM window (the Arm platforms'),
  bounded to the window's buses; outside it reads all ones.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/platform/` (decision 0024).
- Known hazards (README): BAR sizing briefly disables decoding.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Scan each bus once; fuzz target, one-hour campaign.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
