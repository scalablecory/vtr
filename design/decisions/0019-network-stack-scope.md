# 0019: Network stack scope and policies for M1

- Status: accepted (first cut)
- Date: 2026-12-06
- Phase: 4
- Governs: `libraries/net/netstack/`, `libraries/net/tcp/`

## Context
Phase 4 delivers enough IPv4 for M1 (DHCPv4, mDNS, HTTP over TCP) as deterministic, sans-I/O
protocol cores plus one integration (`netstack`). The plan asks for "a defined drop or
reassembly policy" for fragments and for TCP memory budgets. Several RFC features cost code
and state that M1 does not need. Pay-for-use applies: whatever is not selected must not cost
anything.

## Alternatives
- Fragments: reassemble (bounded buffers, timers, an attack surface: overlapping fragments,
  memory exhaustion) or drop. M1 traffic (DHCP, mDNS, HTTP with MSS 1460) never fragments.
- TCP send coalescing: Nagle and delayed ACK reduce packet counts on chatty links, but add
  latency and timers, and interact badly (the 200 ms stall). Immediate ACKs and no Nagle are
  simpler and correct.
- ISN generation: RFC 6528 wants a keyed PRF over the four-tuple. There is no cryptographic
  hash before phase 10.
- Integration shape: one template stack over the device type, or a non-template `stack` with
  a transmit callback. The latter compiles once and keeps device code out of protocol code.

## Decision
- IPv4 fragments are dropped and counted (`fragments_dropped`). Reassembly is phase 9.
- TCP sends immediately (no Nagle) and acknowledges every segment immediately (no delayed
  ACK). Window scaling, SACK and timestamps are phase 9. The MSS option is supported.
- ISN = 4 us clock plus a per-connection offset from a non-cryptographic mix of the
  four-tuple and a boot secret. Recorded as a deviation until phase 10 provides a PRF.
  Superseded by decision 0021 (SipHash-2-4 keyed from platform entropy, 2026-12-07).
- `net::stack` is a non-template class with fixed slot counts (32 TCP connections, 8
  listeners with backlog 8, UDP sockets with 8-datagram queues, 16 ARP-parked frames). Each
  TCP connection gets fixed receive and send rings from caller-supplied memory, so memory is
  bounded and independent per connection. When every slot is busy, TIME-WAIT slots are
  reused.
- The stack is an event source (`poll`, `next_deadline`); protocol processing never resumes
  a coroutine directly, wakeups are queued and resumed from `poll`.
- One interface, one gateway, IPv4 only.

## Consequences
- Fragmented traffic is lost: a peer that sends fragments (or a path with MTU below 1500 and
  DF clear) cannot talk to us. Acceptable for M1, revisited in phase 9.
- More ACK segments than a delayed-ACK stack sends; no Nagle means small writes produce
  small segments. Callers write whole responses.
- Connection-hijacking resistance from ISN unpredictability is weaker than RFC 6528 until
  phase 10.
- The stack's static state is roughly `32 * (rx + tx ring)` plus small tables; it is only
  present in compositions that select the native stack (the Linux sockets build links none
  of it, checked by `m1_footprint_linux`).

## Evidence
- Simulated fault matrix (`netstack_test`, `tcp_test`): loss, duplication, reordering,
  corruption, zero windows, sequence wraparound, hostile random frames, slot recycling.
- Interop on TAP with the Linux kernel, dnsmasq and curl (`m1_linux_tap`), 2026-12-06.
- Standards and deviations: [research/protocols/standards.md](../../research/protocols/standards.md).
