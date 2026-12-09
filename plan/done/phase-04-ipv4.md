# Phase 4: IPv4 network cores

Goal: enough of a network stack for M1, written as deterministic state machines and tested on
the host before it ever touches a device.

Libraries: `ethernet`, `ip`, `udp`, `tcp`, `dhcp`, `mdns`.

- [x] Ethernet framing and validation; ARP with a bounded neighbor cache.
- [x] IPv4 with a routing decision for one interface and gateway, ICMP echo, checksums. No
      fragmentation beyond a defined drop or reassembly policy.
- [x] IPv4 multicast receive and transmit, and IGMP membership for the mDNS group.
- [x] UDP endpoints.
- [x] TCP baseline: explicit wrapping sequence types, three-way handshake, retransmission
      with adaptive RTO, flow control, zero-window handling, orderly and abortive teardown,
      Reno congestion control behind a replaceable interface, reassembly that retains ordered
      slices, independent memory budgets. Listening sockets are required; active open is
      useful for tests.
- [x] DHCPv4 client: discover, request, bind, renew, rebind, expiry, and address-conflict
      handling to the extent the RFC requires.
- [x] mDNS responder: DNS message codec, probing and announcing, answering A queries for the
      host name, conflict handling. Written against the datagram contract, so it runs over
      native UDP and over an io_uring UDP socket alike. The codec is shared with the later
      `dns` library.
- [x] Packet interface concept with a simulated adapter and a Linux TAP adapter driven by
      `uring`.
- [x] Native TCP and UDP pass the phase 2 stream and datagram contract suites, so they are
      interchangeable with io_uring sockets beneath any consumer.
- [x] Simulated multi-endpoint tests: loss, duplication, reordering, zero windows, sequence
      wraparound, hostile peers, timer interactions, DHCP server silence and NAKs.
- [x] Interoperability on the host through TAP: ping, a Linux TCP peer, a real DHCP server,
      `avahi` or `systemd-resolved` resolving the mDNS name. (dnsmasq, curl, ping; the name is
      resolved by an independent querier and `dig`, since avahi cannot run unprivileged.)
- [x] A dated standards register of the RFCs and errata implemented
      ([research/protocols/standards.md](../../research/protocols/standards.md)).

Exit criteria: the stack survives the simulation fault matrix; a Linux process attached to
TAP obtains a lease, is resolvable by name, and exchanges TCP data with the kernel's stack;
the mDNS responder also works over an io_uring UDP socket.
