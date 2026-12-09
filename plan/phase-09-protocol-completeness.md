# Phase 9: Protocol completeness

- [ ] IPv6, ICMPv6, neighbor discovery, SLAAC, DHCPv6, PMTU discovery.
- [ ] TCP: SACK, timestamps, ECN, RACK/TLP, CUBIC, pacing (window scaling, Nagle, delayed
      ACK and the SYN backlog policy land in phase 6b).
- [ ] TCP timestamps and PAWS come first in this phase: until they exist, window shifts
      above 0 toward non-local peers are refused (phase 6c), so larger buffers and any
      use beyond a LAN wait on them.
- [ ] TCP: SYN cookies (possible once timestamps carry the window scale); UDP sockets matched by address as well as
      port; IPv4 output fragmentation for datagrams over the MTU.
- IPv4 PMTU discovery moved to phase 6c (owner, 2026-12-07); IPv6 PMTU discovery stays
  here with IPv6.
- [ ] `dns`: asynchronous client and caching resolver; mDNS over IPv6, AAAA records and
      DNS-SD (the M1 responder answers A only, so the HTTP service cannot be browsed).
      With it, `ntp` servers given by name, re-resolved no faster than the TTL (RFC 4330
      10.6 and 10.7, `rfc4330.md` row 21).
- [ ] DHCP: interface MTU (option 26), classless static routes (option 121), long
      options (RFC 3396).
- [ ] virtio-net: mergeable receive buffers, TSO/GSO, indirect descriptors (those not
      adopted in phase 6c); PCI configuration through ECAM (MCFG).
- [ ] Per-core connection lookup and flow steering with multiqueue VirtIO.
- [ ] Differential testing against Linux across the extended feature set (the M1 feature
      set is covered in phase 6c).
- [ ] `http` client and gateway, from the phase 8 matrix (`rfc9112.md`, rows 36, 48, 51;
      moved here by Claude under the 2026-12-09 delegation): a user agent replaces an
      obs-fold in a response with SP instead of refusing it (RFC 9112 5.2, MUST; the
      parser's views must be rewritable in place); tests through a raw-socket peer that
      the reverse proxy drops `Connection` and the fields it lists, in both directions,
      and answers a malformed upstream response with 502 and closes upstream.
- [ ] `multicore-http` tails, from the phase 8 rerun (`research/benchmarks/m2.md`): at 8
      connections on 4 executors vtr serves 184k req/s with a p99 of 804 µs against
      epoll's 218k and 109 µs, and its p99 at 64 and 256 connections is 1.4 to 2.3 times
      epoll's; oversubscribed (8 executors sharing the threads with wrk) it serves 18 to
      20% less. Profile both, fix what is in vtr, and rerun.
