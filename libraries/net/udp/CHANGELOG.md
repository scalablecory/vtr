# Changelog: udp

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The example `udp_report` fails when a line could not be sent.
- The usage guide's first program sends to Linux's own sockets, through a TUN device, over
  IPv4 and IPv6 (`udp_report`; its test `udp_report_runs` is skipped where Linux gives no
  such device).
- `packet.hpp` (decision 0240): whole packets between endpoints, over IPv4 and IPv6.
  `write_packet`, `write_headers`, `parse` (a `received`, or an `ip::error` that says why
  not, with `checked`), and `finish` and `write_header` with endpoints and `ip::offload`.
  The calls of `udp.hpp` are unchanged. Fuzz target `udp_datagram_fuzz`.
- A usage guide, `USAGE.md`, with three tested examples (`udp_report`, `udp_answer`,
  `udp_in_place`) in place of `udp_example`, written to these calls. The README has the
  common shape.
- Known hazards (README), both older than their entry:
  - `finish` and `write_header` check no length.
  - A datagram without a checksum is accepted over IPv4.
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
