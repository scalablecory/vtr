# Changelog: netstack

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased (phase 6c, milestone M1c)

- IPv4 path MTU discovery (RFC 1191), pulled forward from phase 9: DF on everything sent used to make any path under 1500 bytes a black hole. A validated "fragmentation needed" lowers a per-destination estimate (eight kept, aged after 10 minutes; floor 576) that TCP connections follow at once and UDP sends are checked against (`udp_error::mtu`); TCP black-hole detection lowers it when no ICMP comes. `stack::path_mtu(dst)`; stats `path_mtu_lowered`, `path_mtu_black_holes`, `path_mtu_clamped`, `path_mtu_expired`.
- Fix: closing a listener left its half-open connections (and completed ones a full backlog had not taken) owned by no one, never reclaimed once they completed. They are now reset with the backlog.
- Fix: an ICMP echo request larger than one frame (reassembled) got no reply; the reply is now truncated to one frame (RFC 1122 3.2.2.6).
- Fix: a TCP writer woken for send room could find it taken by a write made before it resumed, and reported `canceled`. The stack now writes for the waiting writer when room appears.
- Fix: TCP output took a segment from the connection before it had a frame, and a frame the device refused was dropped: either way the segment waited for the retransmission timer and cwnd collapsed. The frame is now taken first; a refused segment goes back to its connection (`tcp::connection::not_sent`); while output is blocked no connection takes segments until a 1 ms retry (local backpressure). Stats `tcp_output_blocked`, `tcp_segments_refused`.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Address conflict defense (RFC 5227), keyed connection index, timer heap, draining connections reclaimed.
- Received data skips the TCP receive ring when a reader waits; `write_owned` sends leases without the send-ring copy.
- Counters for every layer; fixes for two neighbor-cache leaks.
- RFC 9293, 1122, 2236 compliance; fuzz target over stack input.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
