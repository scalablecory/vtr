# Changelog: ethernet

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- A usage guide, `USAGE.md`, with three tested examples (`ethernet_who_has`,
  `ethernet_send`, `ethernet_watch`) in place of `ethernet_example`. The README has the
  common shape.
- Known hazards (README), all of them older than their entry:
  - An expired neighbour is given out once.
  - Without `service`, a resolution can stay open for good.
  - An evicted resolution is not reported.
  - `lookup` alone ages an entry.
  - Buffers are not checked on output.
- `type_ipv6` (0x86dd).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/net/` (decision 0024).
- Known hazards (README): ARP is unauthenticated.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- `neighbor_cache::next_deadline()` is O(1): a lower bound kept as retries are scheduled, exact after `service()` (it scanned every entry).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Neighbor cache: `suspect` (negative advice from a retransmitting transport, RFC 1122 3.3.1.4) and a side-effect-free presence check.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
