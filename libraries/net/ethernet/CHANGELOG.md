# Changelog: ethernet

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The usage guide's first program is found by Linux, through a TAP device
  (`ethernet_who_has`; its test `ethernet_who_has_runs` is skipped where Linux gives no
  such device). Fixed there: the example gave no answer to a question of 42 bytes, as
  Linux asks on a TAP device, because it wrote its answer of 60 into the part that was
  read. The second, `ethernet_ping`, answers Linux's `ping` as well.
- `resolver<N>` (`resolver.hpp`, decision 0240): the way from an IPv4 address to a MAC
  address, with its questions and failures pulled by `next_output`. It is made of
  `neighbor_cache`, which has `begin` and `next_due` for it.
- `frame.hpp`: `write_frame`, with a `vlan_tag` too, `write_arp_frame`, `write_arp_reply`,
  `payload_of`, `parse_tag`. Fuzz target `ethernet_frame_fuzz`.
- `ethernet` depends on `ip`, which is header-only.
- A usage guide, `USAGE.md`, with five tested examples (`ethernet_who_has`,
  `ethernet_ping`, `ethernet_send`, `ethernet_watch`, `ethernet_report`) in place of
  `ethernet_example`, written to these calls. The README has the common shape.
- Fixed: an expired neighbour was given out once and then not until it had answered again,
  so a constant sender stalled once a minute. `lookup` now gives its address for as long
  as the requests take.
- Fixed: an entry evicted while it was being resolved was never reported. It is no longer
  evicted: `want_request` refuses a new address while half of the entries are being
  resolved, and `learn` returns false if no entry has a MAC address to evict.
- Known hazards (README), all but the second older than their entry:
  - Without `next_output` or `service`, a resolution can stay open for good.
  - An address can be refused.
  - Strangers can push out a neighbour.
  - `lookup` alone ages an entry.
  - `write` and `write_arp` do not check their buffer.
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
