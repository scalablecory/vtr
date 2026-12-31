# 0022: M1b scope and network policies

- Status: accepted
- Date: 2026-12-07
- Phase: 6b
- Supersedes: the policy parts of decision 0019 named below
- Governs: `examples/web-app/`, `hal/virtio/`, `libraries/core/time/`,
  `libraries/io/async-io/`, `libraries/net/dhcp/`, `libraries/net/http/`,
  `libraries/net/ip/`, `libraries/net/mdns/`, `libraries/net/netstack/`,
  `libraries/net/tcp/`, `platforms/web-host/`

## Amendments
- 2026-12-07 (owner): IPv4 path MTU discovery leaves "Stays deferred" and is done in
  phase 6c. Setting DF while treating "fragmentation needed" as a soft error only was a
  black hole on paths under 1500 bytes.
- 2026-12-07: this record was written and marked accepted by its implementer in one
  session, so its deferrals and deviations were proposals (plan/rules.md) until the
  review below.

## Owner review (2026-12-07)
The owner reviewed every deferral and deviation in this record and accepted it with the
changes below. Where a paragraph under "Decisions" disagrees with this section, this
section holds; the work is in phase 6c unless another phase is named.

Changed:
- **Path MTU discovery**: done in phase 6c (see Amendments), not deferred.
- **VirtIO DEVICE_NEEDS_RESET**: watched. The bit is read on the config-change interrupt
  and in `link_changed()`; the device is then treated as link down and counted.
- **Bulk services in the M1 app**: a build option, off in the default image and on in
  the test images. Chargen on an open port is an abuse service whatever its size.
- **mDNS TTL**: responses leave with IP TTL 255 (RFC 6762 section 11) through a
  per-socket TTL, which also replaces "TTL is a per-stack setting" for sockets that set
  one. The Diffserv field stays per stack.
- **mDNS QU questions**: multicast when the record was not multicast within a quarter of
  its TTL, unicast otherwise (RFC 6762 5.4). Name compression stays unmet.
- **Window scaling without PAWS**: still deferred to phase 9, but the stated reason was
  wrong: at the measured 300 to 400 MB/s the sequence space wraps in about 10 s, not
  minutes. It is a known hazard, and a window shift above 0 toward a non-local peer is
  refused until timestamps exist. Timestamps and PAWS are the first TCP item of phase 9.
  Enforced (2026-12-08) per connection, not as a configuration error: the netstack sets
  `window_scaling` off for a connection whose peer is not on the interface's subnet. Its
  window is then at most 65535 whatever the receive buffer. A composition's buffer
  size cannot produce a scaled window off-link, and on-link connections keep it.
- **DHCP initial delay**: a config field, `initial_delay_max`, default zero (the boot
  target), so the RFC 2131 4.4.1 wait can be turned on where many machines start
  together.
- **Slowloris**: per-peer caps and adaptive timeouts are a scheduled item of phase 12,
  not an unscheduled candidate.

Accepted as written: the TCP values that follow current practice (200 ms minimum RTO,
initial window 10, MSL 30 s, 40 ms delayed ACK, `min_mss` 64, the challenge ACK budget,
the 60 s orphaned FIN-WAIT-2 limit); the security-motivated deviations (redirects
ignored, source routes dropped, ICMP unreachables soft in synchronized states,
overlapping fragments discarded, the 30 s reassembly timeout); the obsolete requirements
left unmet (IP options to and from transports, RFC 1042 frames, the 576-byte off-subnet
MSS, Record Route and Timestamp reflection, the echo client, Parameter Problem); the
scope limits that belong to phase 9 (one default gateway, ECN, SYN cookies, mDNS name
compression); the two unmet TCP SHOULDs (SHLD-9, SHLD-17); and the design choices (urgent
data inline, the ephemeral port range, keep-alive off by default, table hashing, the two
HTTP handler kinds, retention, Date, trailers, the last-request close, the SYN backlog
policy, the neighbor cache policy, address conflict handling, the DHCP lease handling).

Acceptance is of the choice, not of evidence that the code makes it: most of these rows
cite no test in the matrices, and phase 6c section 7 adds them.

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
ECN, RACK/TLP, CUBIC, pacing, DNS-SD, multiqueue. (IPv4 PMTU discovery was here; it is
done in phase 6c, see Amendments.) DHCP INFORM (no static configuration in M1) and relay
agent fields. Legacy and packed virtqueues. TLS, multicore, the HTTP client, real hardware.
Reasons: none of these is required by the M1 application's standards subset, and each has
its own phase with the infrastructure it needs (crypto, multicore, a second address family).

## Decisions
- **1. Reassembly** (supersedes 0019 "fragments are dropped"): reassembled into leases from a
  pool the composition supplies (`stack::enable_reassembly`); without one, fragments are
  dropped and counted as before. A bounded number of datagrams in progress (the pool size),
  a fixed 30 s timeout (RFC 1122 recommends 60-120 s; a shorter value bounds memory held by
  attackers, and is recorded as a deviation), the oldest datagram evicted when all are busy.
  Overlapping fragments discard the whole datagram (RFC 5722 applied to IPv4, as RFC 8200
  and Linux do); exact duplicates are ignored. ICMP time exceeded (code 1) on timeout when
  fragment zero arrived.
- **2. Source routes**: datagrams with LSRR or SSRR options are dropped (RFC 7126 section
  4.3, 4.4 recommendation), a deliberate deviation from RFC 1122 3.2.1.8 and 4.2.3.8
  (act as the final destination and reverse the route). Other options are validated for
  syntax and ignored; malformed options drop the datagram. Options are never forwarded
  (we never forward).
- **3. ICMP errors**: port unreachable for UDP and protocol unreachable, only for unicast
  datagrams that are not fragments other than the first, and never about ICMP errors
  (RFC 1122 3.2.2); a token bucket limits all generated errors (default 10 per second, burst
  10; RFC 1812 4.3.2.8 style). Received errors are matched to TCP connections by the quoted
  four-tuple and checked against the send window (RFC 5927 4.1: SND.UNA <= seq < SND.NXT).
  Hard errors (protocol, port unreachable) abort connections in SYN-SENT; in synchronized
  states every error is soft (RFC 5461) and only changes the reported error if the
  connection later times out. UDP sockets keep the last error for `take_error()` (RFC 1122
  4.1.3.3 requires passing errors up; a query interface keeps receive loops unchanged).
- **4. Nagle and delayed ACK** (supersede 0019 "immediate ACKs, no Nagle"): on by default
  (RFC 1122 4.2.3.2, 4.2.3.4) with per-connection opt-out (`tcp::config::nodelay`,
  `quickack`). Delayed ACKs: at most 40 ms (Linux's minimum; RFC 1122 allows 500 ms; 200 ms,
  the first choice, equals the 200 ms minimum RTO, so a lone tail segment held by Nagle
  timed out spuriously at the sender before its ACK left, found 2026-12-07), an ACK for at least every second full-sized
  segment, immediate ACKs for out-of-order segments and for segments that fill a hole
  (RFC 5681 4.2), and for FIN. The HTTP server sets `nodelay` (it writes whole responses; Nagle would hold
  the tail of a response behind the ACK of its head).
- **5. Window scaling**: RFC 7323 section 2 only (the option and shift); without timestamps
  there is no PAWS. (Corrected 2026-12-08: this was accepted "because sequence wrap at M1
  speeds takes minutes", which is wrong. At the measured 300 to 400 MB/s the 4 GiB
  sequence space wraps in about 10 s, within a segment's possible lifetime off the local
  link. See the amendment above: the netstack offers scaling only to on-link peers.) Our
  shift is the smallest that covers the receive buffer.
- **6. Challenge ACKs**: at most 10 per second per stack (RFC 5961 section 7; Linux uses a
  per-host limit too, with randomization added after CVE-2016-5696; the limit here is
  per stack, through a `tcp::challenge_limiter` shared by its connections, and each
  one-second window's budget is drawn uniformly from [5, 15) by the stack generator).
  Unacceptable ACKs (RFC 5961 5.2: outside [SND.UNA - MAX.SND.WND, SND.NXT]) are dropped
  with a challenge ACK through the same limiter.
- **7. Urgent data**: delivered inline (RFC 6093 semantics; RFC 9293 3.8.5 permits it), never
  dropped and never out of band. The receive urgent pointer is tracked and the application
  can ask how many readable bytes precede the mark (`urgent_offset`, RFC 9293 MUST-31/32);
  `mark_urgent` sends URG with the pointer at the end of what was written.
- **8. Minimum RTO**: 200 ms (`tcp::config::rto_min`), not the 1 s RFC 6298 2.4 says an RTO
  SHOULD be rounded up to: the M1 links are local (a TAP, a virtio NIC under QEMU, LANs),
  where a 1 s floor turns every tail loss into a one-second stall; Linux uses the same
  200 ms. Configurable per stack. The initial RTO stays 1 s (2.1), and after a SYN or
  SYN-ACK timeout the RTO restarts at 3 s when data begins (5.7; missing until the
  compliance matrix found it on 2026-12-07).
- **9. Initial congestion window**: 10 segments (RFC 6928, Experimental, which every major
  stack deploys), not RFC 5681 3.1's MUST of at most 4 (2 to 4 by MSS). An HTTP response
  of a few kilobytes then leaves in one round trip. `tcp::config::initial_window` sets it;
  4 or fewer gives RFC 5681 alone. After a lost SYN or SYN-ACK it is one segment, as 3.1
  requires (missing until the compliance matrix found it on 2026-12-07, with the growth of
  cwnd on the ACK of a SYN-ACK, limited transmit and restart after idle).
- **10. IPv4 host-requirement choices** (RFC 1122 matrix, 2026-12-07):
  - One default gateway per interface, the first router DHCP offers or the configured
    one. RFC 1122 3.3.1.2 and 3.3.1.5 ask for several and for switching away from a
    failed one (MUSTs). The M1 networks are LANs with one router. A dead next hop is
    still detected (negative advice and ARP failure). Several gateways come with
    routing (phase 9).
  - ICMP Redirects are ignored, against 3.2.2.2's MUSTs to update a route cache. There
    is no route cache to update, and accepting redirects lets anyone on the LAN steer
    traffic; Linux and the BSDs make it a switch for the same reason.
  - The MSS starts at the interface's (1460), even toward destinations off the subnet,
    and path MTU discovery lowers it per destination (phase 6c). 3.3.3 says SHOULD send
    at most 576 there, a rule from before path MTU discovery that no current stack
    follows.
  - Only the forms of the received datagram are kept: no IP options to or from
    transports (with the source-route deviation above), no received TOS passed up, no
    Parameter Problem messages (SHOULD), no ICMP echo client (SHOULD), and Record Route
    and Timestamp options are not reflected in echo replies (SHOULD).
  - Ethernet II only: IEEE 802.3 frames with an 802.2 SNAP header (RFC 1042) are
    dropped (receiving them is a SHOULD). No current IPv4 network sends them.
- **11. TCP host-requirement choices** (RFC 9293 matrix, 2026-12-07):
  - MSL is taken as 30 s, so TIME-WAIT (2 MSL, MUST-13) lasts 60 s, as in Linux. RFC 9293
    calls its 2-minute MSL an engineering choice. ISNs advance with a 4 us clock under a
    per-stack key (RFC 6528), and a slot in TIME-WAIT is the first to be reclaimed.
  - ICMP destination unreachable codes 2 to 4 abort a connection only in SYN-SENT. In
    synchronized states they are soft errors, reported if the connection times out.
    SHLD-26 asks for an abort, but RFC 5927 and RFC 5461 advise against it: a forged ICMP
    message must not reset a connection. Codes 0, 1 and 5 never abort (MUST-56).
  - Two SHOULDs are not met:
    - No notice to the application when R1 retransmissions are reached (SHLD-9): the
      stream API reports only the final error. IP does get its negative advice
      (MUST-20).
    - A peer that shrinks its window under data already in flight (itself a SHOULD NOT)
      and keeps it shrunk for the whole R2 period could be timed out (SHLD-17).
  - The Diffserv field and TTL are per-stack settings (`stack_config::tos`, `ttl`,
    MUST-48 and MUST-49). A composition is one application, and a per-connection field
    would cost every connection a byte.
- **12. Smallest peer MSS**: a peer MSS below `tcp::config::min_mss` (64) is raised to it.
  RFC 9293 lets the peer's MSS bound what we send, but honoring 1 makes a response take
  hundreds of one-byte segments and holds a slot for minutes (the CVE-2019-11479 class;
  Linux added `tcp_min_snd_mss`, default 48). The simulated composition found it: garbage
  SYNs with valid checksums wedged the server.
- **13. Keep-alive**: off by default (RFC 1122 4.2.3.6 MUST default off), per-connection
  opt-in with interval at least 2 hours by default.
- **14. SYN backlog under flood**: (Phase 9, 2026-12-10: SYN cookies, on by default,
  answer a SYN that would evict; the options ride in the timestamp, decision 0042's
  timestamps having made that possible. What follows is the policy with `syn_cookies` off,
  and where a cookie's ACK needs a slot.) A half-open connection may take any free slot.
  When none is free, whoever needs one (a new SYN or an outgoing connect) first reclaims a
  connection the application has closed and that has nothing left to deliver: TIME-WAIT,
  then FIN-WAIT-2, LAST-ACK or CLOSING with all data acknowledged (only FINs outstanding;
  the peer has everything we sent). Failing that, a SYN is dropped while any connection is
  draining (closing, or in TIME-WAIT with the application yet to close its stream): those
  free their slots within a round trip or a scheduling pass, and the client retransmits
  its SYN, as when a Linux backlog is full. Only with nothing draining, as under a SYN
  flood, is the oldest SYN-RECEIVED connection evicted (reset silently; RFC 4987 3.3,
  "oldest drop"); legitimate clients that complete the handshake within one eviction cycle
  (as many new SYNs as there are slots) succeed. Drops and evictions are telemetry
  counters. History: a per-listener budget first capped half-open connections at the
  accept backlog (8), then at half the slots (16), each time until a wave of wrk clients
  reconnecting together (the HTTP server closed a connection after 1,000 requests then, so
  they all reached it at once) exceeded it and the budget evicted legitimate handshakes
  while slots were free. Removing the budget was not enough: the wave's old connections
  were still draining (the server's lingering close holds a stream until its task sees
  EOF, and the SYNs arrive in the same receive batch), so the evictions moved to a full
  table. Measured 2026-12-07 with 24 wrk connections against the image: 8 read errors with
  the budget of 16, 6 with eviction on a full table, none with reclaim and
  drop-while-draining. The cost: an attacker who can complete handshakes and keep
  connections draining (zero window on our FIN) turns a concurrent SYN flood's evictions
  into drops; that is the connection-exhaustion class the HTTP server's limits already
  address.
- **15. DHCP**: INIT-REBOOT when the composition supplies lease storage (a `dhcp::lease_store`
  template argument; none by default, compiled out); RELEASE on orderly stop (configurable;
  the TAP build with a lease file keeps the lease instead), holding the address 100 ms so
  the unicast RELEASE can resolve; on link loss the client keeps the lease and verifies it
  on link return (INIT-REBOOT with the known address, RFC 2131 3.2 and 4.4.2), so a move
  to another network gets a NAK and a fresh lease, and silence keeps a lease that is still
  running. No random 1-10 s wait before the first DISCOVER (RFC 2131 4.4.1, SHOULD): it
  would add up to 10 s to every boot, and the random xid, backoff jitter and RFC 5227
  probe delays already desynchronize clients that start together. An offered address is
  probed as RFC 5227 2.1.1 says (a random wait up to 1 s, three probes 1-2 s apart, 2 s
  for late answers), which puts about 5 s between the ACK and binding; the boot-to-ready
  target allows for it.
- **16. VirtIO DEVICE_NEEDS_RESET** (VIRTIO 1.2 2.1.1, SHOULD NOT): the driver does not watch
  the bit; recovering would need a re-initialization that the compositions do not do, and
  QEMU's network device never sets it. A device in that state stops completing buffers,
  which the stack sees as a dead link.
- **17. Ephemeral ports**: 49152-65535, the dynamic range of RFC 6335, not the whole of
  1024-65535 that RFC 6056 3.2 recommends (SHOULD): a composition may bind service ports
  after it has started connecting, and the dynamic range keeps clear of them (Windows and
  FreeBSD do the same). Listening ports are never handed out.
- **18. Address conflicts** (RFC 5227 2.4): the stack defends its address once; a second
  conflict within 10 s resets its TCP connections, unconfigures the interface and calls
  an address-lost hook, through which the DHCP client starts over.
- **19. mDNS**: goodbye packets (TTL 0, no cache-flush bit) on stop, before a rename and when
  the address goes away, not when it changes (the cache-flush bit of the announcements
  replaces it, RFC 6762 8.4); NSEC for the record types we do not have on our name, and as additional
  data with A answers (RFC 6762 6.1); a conflict seen after probing re-probes the same name
  (RFC 6762 9); a lost simultaneous-probe tie-break waits 1 s and probes again (8.2); only a
  response defending the name while we probe renames us. Renames are at least 1 s apart,
  which keeps under 8.1's 15-conflicts-in-10-s limit without a separate counter.
  Unmet SHOULDs of RFC 6762 (2026-12-07 matrix): QU questions are always answered by
  unicast, never multicast when the record was not multicast recently (5.4; multicast
  answers to QM questions keep caches fresh); unicast answers leave with the stack's TTL,
  not 255 (11; only 2004 draft queriers check it, and a per-socket TTL would be a
  stack feature for one caller); names are not compressed (18.14; each message names one
  record set).
- **20. Table hashing** (closes the decision 0019 deviation): connections are found through an
  open-addressing index keyed with SipHash-2-4 under a subkey of the stack secret, so a
  remote peer cannot choose four-tuples that collide. The neighbor cache stays a 16-entry
  array searched linearly: it has no hash function to attack and its size does not depend
  on traffic, so keying it would add nothing. Connection timers live in a binary heap, and
  interrupt waiters in a bitmask kept with the table, so per-packet and per-poll work does
  not grow with slot counts (`netstack_bench` checks 1 against 32 connections).
- **21. virtio offloads**: EVENT_IDX, CSUM and GUEST_CSUM are negotiated when offered and can
  be turned off per composition; the stack learns transmit offload from the device's
  capabilities and the receive verdict per frame, so one stack binary serves devices with
  and without offloads. Segmentation offloads (TSO/GSO, LRO) stay deferred with phase 9.
- **22. HTTP handler kinds**: two, chosen at compile time by the handler's shape, not a runtime
  flag, so a buffered composition carries no streaming code (footprint gate). Buffered
  handlers keep the M1 shape; streaming handlers are coroutines that pull the body (the
  pull is the backpressure: an unread body stays in the transport's window) and push the
  response, chunked unless a length is declared. A streaming response finished before its
  first flush goes out with a Content-Length.
- **23. Retention**: a buffered handler keeps a request past its call by detaching the
  connection buffer (no copy; the connection continues with a fresh buffer), charged its
  full capacity against a `retention_budget` the composition owns and shares, because the
  capacity is what the pool loses; forwarding sends the detached buffer as the response
  body without a copy. Slicing a detached buffer into shared views stays with the buffer
  library (`share()`, decision 0012).
- **24. Date**: sent only by handlers that expose a wall clock (`unix_time()`), as RFC 9110
  6.6.1 requires of servers without a reliable clock; the bootable image has none in M1
  and sends none.
- **25. Trailers**: exposed to handlers, stored as field entries of their own after the
  header fields (`max_trailer` bounds their bytes and entries), never merged into the
  header fields (RFC 9110 6.5.1).

- **26. Last request on a connection**: the response to the last request a connection may
  carry (`max_requests_per_connection`) says `Connection: close` (RFC 9112 9.6); closing
  without saying so made wrk lose the request it had already sent on the connection. The
  server has no such limit by default (the owner: no limit that nobody configured).
- **27. Accept backlog overflow**: a connection that completes its handshake while the
  listener's backlog is full stays established and is queued as soon as `accept` makes
  room, so clients of server-speaks-first protocols are not left waiting.
- **28. Bulk services in the M1 app**: TCP discard (RFC 863, port 9) and chargen (RFC 864,
  port 19), two sessions each, are an optional environment capability that all three
  compositions provide. They give the interoperability, impairment and throughput tests
  bulk transfer in each direction without adding streaming handlers (and their code) to
  the image. They cost about 1 KiB of code and nothing while idle; a composition that
  does not want them leaves out `discard_listener()` and `chargen_listener()`.

- **29. Neighbor cache under pressure**: a full cache evicts the least recently used entry
  that has a MAC address (changed 2026-12-24: until then resolutions in progress too, which
  were then never reported). Resolutions are started for at most half of the entries, and a
  frame for an address refused so is dropped at once, not parked. A resolution's give-up is
  a scheduled deadline like its retries.
- **30. Slowloris**: no per-peer limits in M1. Head (10 s) and idle (30 s) timeouts bound
  each slow connection, and with 32 slots enough slow peers deny service while they last
  (`m1_sim_exhaustion` measures it); the stack sheds the excess by dropping SYNs and
  recovers fully afterwards. Per-peer caps and adaptive timeouts are candidates for the
  phase 12 hardening work (not scheduled; the owner decides).
- **31. Orphaned FIN-WAIT-2**: a connection the application has closed waits at most
  `tcp::config::orphan_fin_timeout` (60 s, Linux's `tcp_fin_timeout`) for the peer's FIN,
  then is dropped silently. Without it a peer that never closes (the soak test's
  kept-alive client in CLOSE-WAIT) held a connection slot forever. A connection the
  application still holds after `shutdown_write` waits as long as the application likes.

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
