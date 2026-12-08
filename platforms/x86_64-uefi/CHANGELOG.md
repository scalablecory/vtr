# Changelog: x86_64-uefi

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- TSC frequency from kvmclock (platform stage 42 to 11 ms); RDSEED/RDRAND entropy.
- Timer deadlines no longer fire early; idle race fixed.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
