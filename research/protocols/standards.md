# Standards register

The RFCs (and other specifications) the implementation follows, with the parts implemented
and the deviations. Dated; update the date of an entry when its scope changes. Errata: none
of the verified errata for these documents is implemented specifically yet; entries say so
where an erratum is known to matter.

Phase 6b ([plan/phase-06b-m1-completion-m1b.md](../../plan/phase-06b-m1-completion-m1b.md), milestone M1b) closes most deviations listed here for
the M1 scope: fragment reassembly, ICMP errors, IGMP leave, ongoing address defense, IPv4
options, Nagle and delayed ACK, window scaling, challenge ACK throttling, a keyed ISN PRF,
DHCP option overload, RELEASE and INIT-REBOOT, mDNS goodbye packets and NSEC, and virtio
event index and checksum offload. It also adds requirement-level compliance matrices
under `compliance/`. Rows change when the work lands.

| Specification | Library | Implemented | Not implemented / deviations | Date |
|---|---|---|---|---|
| IEEE 802.3 Ethernet II framing | ethernet | Ethernet II header, VLAN-tagged frames dropped | 802.1Q, jumbo frames | 2026-12-06 |
| RFC 826 ARP | ethernet, netstack | Request/reply, bounded neighbor cache with retries and expiry, frames parked during resolution (16) | Proxy ARP | 2026-12-06 |
| RFC 5227 IPv4 address conflict detection | netstack, dhcp | ARP probe of a DHCP-offered address, conflict reported to DHCP (DECLINE); gratuitous announcement on configure; ongoing defense (2.4 policy b: defend once, address lost on a second conflict within 10 s) | | 2026-12-07 |
| RFC 791 IPv4 | ip, netstack | Header parse/validate, checksum, option syntax validation (unknown options ignored), reassembly with bounded memory (decision 0022), one interface with netmask and gateway, TTL | LSRR/SSRR datagrams are dropped (RFC 7126); no forwarding | 2026-12-07 |
| RFC 1122 host requirements | ip, tcp, netstack | Silent discard of invalid datagrams, broadcast handling, reassembly (3.3.2) with ICMP time exceeded, ICMP error rules (3.2.2), TCP items listed below | Source routes dropped rather than reversed (3.2.1.8, 4.2.3.8; decision 0022); reassembly timeout 30 s instead of the recommended 60-120 s | 2026-12-07 |
| RFC 792 ICMP | ip, netstack | Echo reply; destination unreachable (port, protocol) and time exceeded (reassembly) generated with a token bucket; received errors delivered to TCP and UDP | Echo to broadcast/multicast discarded (permitted); redirects and source quench ignored (RFC 6633) | 2026-12-07 |
| RFC 1112 / RFC 2236 IGMPv2 | ip, netstack | Unsolicited report and one repeat on join, random delayed responses to general and group queries, report suppression, IGMPv1 querier compatibility (v1 reports, no Leave), Leave when last reporter; multicast MAC mapping | IGMPv3 | 2026-12-07 |
| RFC 768 UDP | udp, netstack | Checksum generation and verification (zero accepted on receive) | | 2026-12-06 |
| RFC 9293 TCP | tcp, netstack | Full state machine, wrapping sequence arithmetic, MSS option, retransmission, flow control, zero-window persist, sender and receiver SWS avoidance, Nagle (per-connection opt-out), TIME-WAIT, RST validation, urgent pointer tracked and reported with data inline (RFC 6093), RFC 5961 5.2 ACK range check | SACK, timestamps (phase 9); urgent data is never out of band; SYN backlog evicts the oldest half-open connection, no SYN cookies (decision 0022) | 2026-12-07 |
| RFC 1122 4.2.3 TCP host items | tcp | Delayed ACK (at most 200 ms, every second full segment, immediate for out-of-order), Nagle with opt-out, keep-alive (off by default, 2 h idle, per connection), soft ICMP errors reported on timeout | | 2026-12-07 |
| RFC 7323 window scaling | tcp | Section 2 only: option on SYN when enabled, used only if both sides offer it, shift from the receive ring size, capped at 14 | Timestamps and PAWS (section 3-5) not implemented (phase 9) | 2026-12-07 |
| RFC 6298 RTO | tcp | SRTT/RTTVAR, Karn's rule, exponential backoff, initial RTO 1 s, 3 s after a SYN timeout (5.7) | Minimum RTO 200 ms, not 1 s (2.4 SHOULD; decision 0022); [matrix](compliance/rfc6298.md) | 2026-12-07 |
| RFC 5681 congestion control | tcp | Slow start, congestion avoidance, fast retransmit/recovery behind a replaceable interface, limited transmit (RFC 3042), restart after idle, one-segment window after a lost SYN; delayed ACKs at most 40 ms | Initial window 10 segments (RFC 6928) by default, configurable (decision 0022); [matrix](compliance/rfc5681.md) | 2026-12-07 |
| RFC 6582 NewReno | tcp | Partial ACK handling, `recover` after a timeout | [matrix](compliance/rfc6582.md) | 2026-12-07 |
| RFC 5961 blind-attack mitigation | tcp, netstack | Challenge ACKs for in-window RST and SYN and for unacceptable ACKs (5.2), limited per stack to 10 per second by default (count and window configurable) with a randomized budget (section 7, CVE-2016-5696) | [matrix](compliance/rfc5961.md) | 2026-12-07 |
| RFC 6528 ISN generation | random, netstack | ISN = 4 us clock + SipHash-2-4 of the four-tuple under a key derived from the stack secret, which comes from the platform entropy source (decision 0021) | [matrix](compliance/rfc6528.md) | 2026-12-07 |
| RFC 6056 port randomization | netstack | Algorithm 3 (simple hash-based): SipHash of the destination under a derived key as the offset, a counter per attempt, range 49152-65535 | | 2026-12-07 |
| RFC 2131 DHCPv4 | dhcp | INIT, SELECTING, REQUESTING, BOUND, RENEWING, REBINDING, expiry, NAK, DECLINE, retransmission backoff, INIT-REBOOT/REBOOTING from stored leases and on link return, RELEASE on stop | INFORM, relays | 2026-12-07 |
| RFC 2132 DHCP options | dhcp | 1, 3, 6, 12, 50, 51, 52 (overload into file and sname), 53, 54, 55, 57, 58, 59, 61 | RFC 3396 long options not joined | 2026-12-07 |
| RFC 1035 DNS messages | mdns (dns codec) | Header, names with compression (bounded), questions, resource records; fuzzed (`dns_message_fuzz`) | | 2026-12-07 |
| RFC 6762 mDNS | mdns | Random initial probe delay, probing (QU first), tie-breaking with 1 s deferral, renaming on defended names, post-probe conflict re-probing (9), announcing, goodbyes (10.1), NSEC negative answers and additional records (6.1), multicast/QU/legacy unicast answers, known-answer suppression, one-second multicast rate limit (probes answered at once) | Response aggregation delay, cache (responder only), services | 2026-12-07 |
| RFC 9110 HTTP semantics | http | Methods as tokens, status codes and reasons used, Content-Length, Expect: 100-continue (sent only once a streaming handler reads), HEAD, trailer fields exposed separately (6.5), Date as IMF-fixdate where a wall clock exists (6.6.1, 5.6.7) | Conditional and range requests | 2026-12-07 |
| RFC 9112 HTTP/1.1 | http | Request line, field syntax, persistent connections, pipelining, chunked transfer coding with extensions and trailers in both directions, streamed bodies, close-delimited responses to HTTP/1.0, smuggling defenses of section 6.3 by rejection | obs-fold and bare LF are rejected, not tolerated | 2026-12-07 |
| VIRTIO 1.2 | virtio | PCI modern transport, split virtqueues, device initialization (3.1.1), virtio-net with VERSION_1, MAC, STATUS, RING_EVENT_IDX (2.7.7, 2.7.10), CSUM and GUEST_CSUM (5.1.6.2, 5.1.6.4) | Legacy and transitional interfaces, packed virtqueues, mergeable buffers, TSO/GSO, multiqueue | 2026-12-07 |
