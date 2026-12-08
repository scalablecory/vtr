# Changelog: mdns

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased (phase 6c, milestone M1c)

- `responder::address_changed()` and `config::address_poll` (default 1 s; zero: never poll): a composition that reports address changes leaves an idle responder with no timer wakeups. `link_changed(true)` takes effect at once instead of within a second.
- An optional third template parameter, an observer told of every state change (`no_observer` by default, compiled away).

- QU questions are answered by multicast when the record was not multicast within a quarter of its TTL, by unicast otherwise (RFC 6762 5.4); they were always unicast.

- Fix: unicast replies left with the stack's default IP TTL (64). The responder now sets TTL 255 on its socket when the socket supports `set_ttl` (RFC 6762 section 11).

- `config::frames`: the responder's coroutine frames come from this resource (default: the profile's).
- Fix: a receive error (not the deadline or stop) sent the responder straight back to the next receive, spinning the core on a broken socket. It now waits out the same time as a timeout and counts the error (`receive_errors`).
- A deadline or wait that cannot be armed (timer heap full) is counted (`timer_failures`); the receive then waits for the next packet, and a failed wait yields (`io::pause_until`).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Goodbyes, NSEC, conflicts after probing, tie-break deferral; DNS message fuzz target.
- Probe delays from the entropy source; link return re-announces.
- RFC 6762 compliance matrix.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
