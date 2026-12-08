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
- [ ] DHCP: interface MTU (option 26), classless static routes (option 121), long
      options (RFC 3396).
- [ ] virtio-net: mergeable receive buffers, TSO/GSO, indirect descriptors (those not
      adopted in phase 6c); PCI configuration through ECAM (MCFG).
- [ ] Per-core connection lookup and flow steering with multiqueue VirtIO.
- [ ] Differential testing against Linux across the extended feature set (the M1 feature
      set is covered in phase 6c).
