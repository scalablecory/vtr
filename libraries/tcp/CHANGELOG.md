# Changelog: tcp

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Nagle, delayed ACK, window scaling, keep-alive, urgent data, challenge-ACK limits, congestion control per RFC 5681/6298.
- Keyed ISNs (RFC 6528); orphaned FIN-WAIT-2 timeout.
- Receive sink (`offer_sink`) and lent send spans (`write_external`, `send_buffer`): no ring copy where the caller hands buffers over.
- RFC 9293 compliance matrix; connection fuzz target.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
