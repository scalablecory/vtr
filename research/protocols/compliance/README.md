# Compliance matrices

Requirement-level compliance for the specifications M1 implements (M1b item 2,
[plan/milestones.md](../../../plan/milestones.md#m1b-definition)). One file per
specification. Each row is one requirement of the subset we implement: its section, its
level, what it asks (paraphrased, not quoted at length), our status, where the code is and
which test covers it.

Status values:

- **met**: implemented as required, with the test named.
- **met (stricter)**: we do more than required or refuse what we may accept; still
  compliant.
- **unmet SHOULD**: a SHOULD we deliberately do not follow; the reason is recorded in
  the row and in [decision 0022](../../../design/decisions/0022-m1b-scope.md).
- **n/a**: outside the implemented subset (a role we do not play, an option we do not
  send, a feature deferred by decision 0022). The reason is given.

No MUST of the implemented subset may be unmet; a row that would be is a bug to fix, or
a deviation recorded in a decision with its reason. Building the matrices found and fixed,
on 2026-12-07: the RTO after a SYN timeout (RFC 6298 5.7); cwnd growing on the ACK of a
SYN-ACK and a multi-segment window after a lost SYN (RFC 5681 3.1); limited transmit and
restart after idle (RFC 5681 3.2, 4.1, SHOULDs); NewReno's `recover` after a timeout
(RFC 6582); a fixed challenge ACK budget (RFC 5961 7, SHOULD); a 200 ms delayed ACK
that let a vtr peer's 200 ms RTO fire before the ACK left; SYNs given up after about 2
minutes, not 3 (RFC 9293 MUST-23); no negative advice to IP after repeated timeouts
(MUST-20); URG ignored with a zero window (MUST-66); TCP connects to broadcast and
multicast addresses accepted (MUST-46); a fixed TTL and no Diffserv setting (RFC 1122
3.2.1.7, RFC 9293 MUST-48); a fixed neighbor cache timeout (RFC 1122 2.3.2.1, SHOULD);
and IGMP messages without the Router Alert option (RFC 2236 2).

Requirement sources: for RFCs written with BCP 14 keywords, every sentence containing
MUST, MUST NOT, SHALL, REQUIRED, SHOULD, SHOULD NOT or RECOMMENDED in the sections that
apply. For RFC 1122 and RFC 9293, their own requirement summary tables. For the older
specifications without keywords (RFC 768, 791, 792, 826, 1035, 1112), the behaviour they
define, as RFC 1122 restates and amends it.

Code references are `library: file` (and function where it helps); tests are ctest names
with the test case where useful. Dated 2026-12-07 unless a row says otherwise.

| Specification | File |
|---|---|
| RFC 1112, RFC 2236 host multicast and IGMPv2 | [rfc2236.md](rfc2236.md) |
| RFC 1122 host requirements (link, IP, UDP) | [rfc1122.md](rfc1122.md) |
| RFC 5681 TCP congestion control | [rfc5681.md](rfc5681.md) |
| RFC 5961 blind in-window attacks | [rfc5961.md](rfc5961.md) |
| RFC 6298 retransmission timer | [rfc6298.md](rfc6298.md) |
| RFC 6528 initial sequence numbers | [rfc6528.md](rfc6528.md) |
| RFC 6582 NewReno | [rfc6582.md](rfc6582.md) |
| RFC 7323 window scaling | [rfc7323.md](rfc7323.md) |
| RFC 9293 TCP | [rfc9293.md](rfc9293.md) |
