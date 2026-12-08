# Changelog: ethernet

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased (phase 6c, milestone M1c)

- `neighbor_cache::next_deadline()` is O(1): a lower bound kept as retries are scheduled, exact after `service()` (it scanned every entry).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Neighbor cache: `suspect` (negative advice from a retransmitting transport, RFC 1122 3.3.1.4) and a side-effect-free presence check.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
