# 0022: M1b scope and network policies

- Status: accepted
- Date: 2026-12-07
- Phase: 6b
- Supersedes: the policy parts of decision 0019 named below

## Context
The post-M1 review (2026-12-07) found the M1-path libraries were a tested subset: no
fragment reassembly, no ICMP errors, no Nagle or delayed ACK, no window scaling, a
predictable ISN, no simulated composition, performance never measured. Phase 6b finishes
them to requirement level for the M1 scope without widening it (IPv4 only, one interface,
single core, HTTP/1.1 server). Several requirements have more than one compliant answer, and
some RFC requirements conflict with later security guidance; this record fixes the choices.

## Pulled forward
From phase 9 (protocol completeness): fragment reassembly, ICMP error generation and
delivery, IGMP leave and query response timers, ongoing ARP address defense, IPv4 option
validation, TCP Nagle, delayed ACK, window scaling (RFC 7323 section 2 only), challenge ACK
throttling, urgent-data handling, keep-alive and a SYN backlog policy; DHCP option overload,
RELEASE, INIT-REBOOT and link-state handling; mDNS goodbyes, NSEC and post-probe conflict
detection. From phases 5 and 7: streaming HTTP bodies, retain/detach/forward of borrowed
views, trailers, SIMD head parsing. From the virtio plan: event index, checksum offload,
link status.

## Stays deferred
IPv6 and everything else in phase 9: SACK, timestamps (and with them PAWS and RTTM),
ECN, RACK/TLP, CUBIC, pacing, PMTU discovery (ICMP "fragmentation needed" is recorded as a
soft error only), DNS-SD, multiqueue. DHCP INFORM (no static configuration in M1) and relay
agent fields. Legacy and packed virtqueues. TLS, multicore, the HTTP client, real hardware.
Reasons: none of these is required by the M1 application's standards subset, and each has
its own phase with the infrastructure it needs (crypto, multicore, a second address family).

## Decisions
- **Reassembly** (supersedes 0019 "fragments are dropped"): reassembled into leases from a
  pool the composition supplies (`stack::enable_reassembly`); without one, fragments are
  dropped and counted as before. A bounded number of datagrams in progress (the pool size),
  a fixed 30 s timeout (RFC 1122 recommends 60-120 s; a shorter value bounds memory held by
  attackers, and is recorded as a deviation), the oldest datagram evicted when all are busy.
  Overlapping fragments discard the whole datagram (RFC 5722 applied to IPv4, as RFC 8200
  and Linux do); exact duplicates are ignored. ICMP time exceeded (code 1) on timeout when
  fragment zero arrived.
- **Source routes**: datagrams with LSRR or SSRR options are dropped (RFC 7126 section
  4.3, 4.4 recommendation), a deliberate deviation from RFC 1122 3.2.1.8 and 4.2.3.8
  (act as the final destination and reverse the route). Other options are validated for
  syntax and ignored; malformed options drop the datagram. Options are never forwarded
  (we never forward).
- **ICMP errors**: port unreachable for UDP and protocol unreachable, only for unicast
  datagrams that are not fragments other than the first, and never about ICMP errors
  (RFC 1122 3.2.2); a token bucket limits all generated errors (default 10 per second, burst
  10; RFC 1812 4.3.2.8 style). Received errors are matched to TCP connections by the quoted
  four-tuple and checked against the send window (RFC 5927 4.1: SND.UNA <= seq < SND.NXT).
  Hard errors (protocol, port unreachable) abort connections in SYN-SENT; in synchronized
  states every error is soft (RFC 5461) and only changes the reported error if the
  connection later times out. UDP sockets keep the last error for `take_error()` (RFC 1122
  4.1.3.3 requires passing errors up; a query interface keeps receive loops unchanged).
- **Nagle and delayed ACK** (supersede 0019 "immediate ACKs, no Nagle"): on by default
  (RFC 1122 4.2.3.2, 4.2.3.4) with per-connection opt-out (`tcp::config::nodelay`,
  `quickack`). Delayed ACKs: at most 200 ms, an ACK for at least every second full-sized
  segment, immediate ACKs for out-of-order segments and for segments that fill a hole
  (RFC 5681 4.2), and for FIN. The HTTP server sets `nodelay` (it writes whole responses; Nagle would hold
  the tail of a response behind the ACK of its head).
- **Window scaling**: RFC 7323 section 2 only (the option and shift); without timestamps
  there is no PAWS, accepted because sequence wrap at M1 speeds takes minutes. Our shift is
  the smallest that covers the receive buffer.
- **Challenge ACKs**: at most 10 per second per stack (RFC 5961 section 7; Linux uses a
  per-host limit too, with randomization added after CVE-2016-5696; the limit here is
  per stack and the bucket refill time is randomized from the stack generator).
- **Urgent data**: the urgent pointer is ignored and urgent bytes are delivered inline as
  ordinary data (RFC 9293 3.8.5 permits the "inline" behavior; RFC 6093 recommends
  applications not use urgent data). Never silently dropped.
- **Keep-alive**: off by default (RFC 1122 4.2.3.6 MUST default off), per-connection
  opt-in with interval at least 2 hours by default.
- **SYN backlog under flood**: no SYN cookies (they cannot carry the window scale option
  without timestamps). Each listener has a bounded half-open budget; when it is full the
  oldest SYN-RECEIVED connection is evicted (reset silently) to admit the new SYN (RFC 4987
  3.3, "oldest drop"). Legitimate clients that complete the handshake within one eviction
  cycle succeed; the eviction count is a telemetry counter.
- **DHCP**: INIT-REBOOT when the composition supplies lease storage (`dhcp::lease_store`);
  RELEASE on orderly stop; on link loss the client keeps the lease and verifies it on link
  return (INIT-REBOOT with the stored address, RFC 2131 3.2 and 4.4.2), so a move to
  another network gets a NAK and a fresh lease.
- **mDNS**: goodbye packets (TTL 0) on stop and before a rename; NSEC for the record types
  we do not have on our name (RFC 6762 6.1); a conflict seen after probing restarts probing
  (RFC 6762 9).

## Consequences
Each of these costs code in compositions that link the native stack; the footprint gates
record the totals. Free when unselected: reassembly memory (no pool, no slots used), keep-
alive and nodelay (fields only). Stated costs: Nagle and delayed ACK add one timer field and
two flags per connection; window scaling one byte per direction; ICMP error generation and
the token buckets about 40 bytes of stack state.

## Evidence
Compliance matrices under `research/protocols/compliance/` map each MUST and SHOULD to code
and a test. Interop: `m1_linux_tap`, `m1_uefi` and the interop/impairment tests in
`tests/integration/`.
