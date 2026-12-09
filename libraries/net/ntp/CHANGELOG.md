# Changelog: ntp

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased, phase 7)

- Experimental: SNTP client and server (RFC 4330 over the RFC 5905 header) on timebase's
  exact TAI time; per-client rate limiting with RATE kisses; fuzz target `ntp_packet_fuzz`;
  chrony interoperability in both directions.
- Phase 7 review fixes (2026-12-09): `query_error::no_timer`: a query arms its deadline
  before sending and `run()` ends when its pause cannot be timed (the timer heap full had
  broken the 15 s floor and the query bound); replies stamped in an announced leap second
  are dropped.
