# Phase 9: Protocol completeness

- [ ] IPv6, ICMPv6, neighbor discovery, SLAAC, DHCPv6, PMTU discovery.
- [ ] TCP: SACK, timestamps, ECN, RACK/TLP, CUBIC, pacing (window scaling, Nagle, delayed
      ACK and the SYN backlog policy land in phase 6b).
- [ ] TCP: PAWS with timestamps; SYN cookies; UDP sockets matched by address as well as
      port; IPv4 output fragmentation for datagrams over the MTU.
- [ ] IPv4 PMTU discovery, unless phase 6c pulled it forward (fragment reassembly lands
      in phase 6b).
- [ ] `dns`: asynchronous client and caching resolver; mDNS over IPv6, AAAA records and
      DNS-SD (the M1 responder answers A only, so the HTTP service cannot be browsed).
- [ ] DHCP: interface MTU (option 26), classless static routes (option 121), long
      options (RFC 3396).
- [ ] virtio-net: mergeable receive buffers, TSO/GSO, indirect descriptors (those not
      adopted in phase 6c); PCI configuration through ECAM (MCFG).
- [ ] Per-core connection lookup and flow steering with multiqueue VirtIO.
- [ ] Differential testing against Linux across the extended feature set (the M1 feature
      set is covered in phase 6c).
