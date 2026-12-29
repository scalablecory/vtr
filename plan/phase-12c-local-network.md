# Phase 12c: The local link, interfaces and network test evidence

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

A second round of the protocol work of [phase 9](done/phase-09-protocol-completeness.md):
devices that find each other without configuration, hosts with several interfaces, and the
evidence of network tests.

**Reached when** every item below is done, or closed by the lead with its reason.

## Items

- [ ] Zero configuration on the local link (GAP-11, GAP-12, GAP-14). M1's premise is a
      device that appears on a network with no configuration. For that:
  - [ ] An mDNS querier with a bounded cache, continuous queries, known-answer
        suppression and DNS-SD browsing. `dns::named_endpoint` routes `.local` names to
        it (RFC 6762 3).
  - [ ] IPv4 link-local addresses (RFC 3927): taken when DHCP fails, given up when a
        lease arrives.
    - [x] `libraries/net/linklocal` (decision 0112): the sans-I/O engine, the agent, the
          ARP broadcast rewrite; netstack's `link_local_host_adapter` and
          `attach_device<Edit>`; DHCP's BROADCAST flag for a `broadcast_host`.
    - [x] The UEFI and twin hosts' `web::link_local` parts, and the hello-web twin's
          fallback test (no DHCP: 169.254.x.y and mDNS answers; a lease: the link-local
          address dropped).
    - [x] A QEMU run of the UEFI image with no DHCP server, then one that starts: the
          console's link-local line, vtr.local over it, and the lease's offer reaching the
          image by the BROADCAST flag (`console_dhcp_host::broadcast_replies` has no test
          that fails without it today). Now `hello_web_link_local_qemu`
          (`examples/hello-web/tests/link_local_qemu_test.py`), 37 s on kvm-x86_64 and
          44 s on qemu-aarch64; its mutation of `link_local_dhcp_host::broadcast_replies`
          is killed.
    - [ ] RFC 3927 2.6.2 with a lease: a 169.254/16 destination is ARPed for directly,
          never sent to the router (`rfc3927.md` row 21; today it goes by the routing
          table), at no cost to an image without the option.
    - [ ] The adversarial review of `linklocal` and the host parts.
    - [x] `linklocal_bench`'s first numbers on a quiet machine, in the README: a whole
      claim 99.26 ns, the ARP rewrite 1.08 ns, under the lock at load 0.93 (2026-12-16).
    - [x] `VTR_WEB_LINK_LOCAL` changes a member of the shared `uefi.hpp`
      (`console_dhcp_host`'s `leased_` and `broadcast_replies()`), which
      `.claude/rules/compositions.md` ("Variant macros") forbids: make it a template
      parameter or a config the image passes, so a mismatch fails to compile, and drop
      the macro (the lead, at the merge, 2026-12-16). Now `link_local_dhcp_host`, the
      set's `dhcp_host` with `web::link_local`, `nic_machine<Nic, Host>`, and a
      `static_assert` in the part; `hello_minimal` and `hello_web` .text -16 bytes.
    - [x] The event log has a link-local line (bound, replaced, given up for a lease), as
      the UEFI console prints today; the twin and `hello_web_qemu` check it. Now
      `host_events::link_local` (bound, lost to a conflict, given up for a lease, given
      up), checked by the twin's link-local cases and by `hello_web_link_local_qemu`
      (the image `hello_web_qemu` boots has a lease from the start, so no line).
    - [x] One probe series per stack: a DHCP probe during the agent's probing restarts
      the other's series. Serialize them or give each its own, with a test of both at
      once. Now `net::probe_series` gives each prober its share (neither reads nor ends
      the other's), the DHCP probe goes first, and the agent waits and starts its series
      again (`engine::interrupted`); `linklocal_stack_test`'s "a DHCP client's probe
      while the agent probes". The UEFI `link_local_dhcp_host` probes through one; a
      composition pairing the agent with a plain `net::dhcp_host_adapter` does not.
      - [ ] `link_local_dhcp_host`'s use of `probe_series` (probe, conflict, done) has
        no unit test: only review and `hello_web_link_local_qemu`, whose run never has
        the two probes overlap, cover it.
      - [ ] The plain `net::dhcp_host_adapter` probes through a `probe_series` too, so no
        composition shares one series (the linklocal README's hazard); measure what it
        costs an image without link-local first (it must stay +0).
    - [ ] `tools/lint/rewrap.py` joined the netstack README's `Untrusted input:`,
      `Footprint gate:` and matrix lines into one paragraph (release then failed): it
      keeps such labelled lines apart, with a fixture.
  - [x] IGMPv3 on the host side (RFC 3376), mirroring the MLDv2 code.
    - [ ] A check against Linux's IGMP querier (a bridge with `multicast_querier` set)
          in the namespace lab: the reports and answers seen by a real querier.
- [ ] More than one interface (GAP-13): a decision record that chooses between stacks
      composed side by side and one stack with an interface table. Either way, a
      single-interface build must not grow, and the web server's API stays what it is
      today: an application serves its handler the same way and accepts connections from
      every NIC, with no per-interface code (the owner, 2026-12-15). Selecting the NICs is
      the host's composition (its options), not the server's or the handler's.
  - [ ] The implementation, moved here from phase 14 (2026-12-13). Cloud instances
        commonly have two NICs, and a Pi has Ethernet and Wi-Fi. It is tested on QEMU
        with two NICs and in the simulator. Phase 14 verifies it on a cloud instance.
- [ ] AF_XDP as a packet device in `hal/linux` (GAP-7). It runs the native stack on a
      real Linux NIC, and on veth in the namespace lab, with zero-copy semantics close to
      the drivers'. It is the packet-device contract's fourth implementation, and it
      gives the TAP path's per-frame cost (GAP-27 item 7) its real answer.
      The owner (2026-12-20) also requires ordinary Linux socket support: preserve
      io_uring TCP/UDP kernel sockets as a first-class selectable path alongside
      AF_XDP feeding the native stack. Applications use the same stream/datagram
      contracts; the composition root chooses the backend. A kernel-socket build
      links no AF_XDP, BPF, UMEM or native TCP/IP machinery. TAP remains the native
      stack's development backend. Report actual copy/zero-copy capabilities and
      selected mode rather than assuming every NIC or veth supports zero-copy;
      see the [Linux AF_XDP documentation](https://docs.kernel.org/networking/af_xdp.html).
- [ ] Fix the protocol deviations (the owner, 2026-12-13: none on output; on input, only
      a named compatibility exception; `plan/rules.md` rule 6). There are 24 `deviation`
      rows in the compliance matrices. Most cite decision 0022 (M1b scope), whose
      acceptance of them the owner does not recognise. Each row becomes the RFC
      behaviour with a test that fails without it, or is reworded as below:
  - [ ] Output: the initial window. `rfc5681.md` row 4 (IW of 10 segments by default;
        RFC 5681 allows 2 to 4). The default becomes RFC 5681's, and RFC 6928's IW10 is
        an explicit option.
  - [ ] Output: IP options from the transport and the application (`rfc1122.md` rows
        25, 4.1.3.2 rows 3 and 4; `rfc9293.md` MUST-51).
  - [ ] Input: received IP options passed up to the transport and the application
        (`rfc1122.md` rows 26, 142, 4.1.3.2 row 2).
  - [ ] Input: ICMP Redirects update a route cache, Host and Net, accepted only from
        the current first-hop gateway (RFC 1122 3.2.2.2) (`rfc1122.md` rows 44, 45;
        `rfc792.md` row 7).
  - [ ] Routing: a route cache, several default gateways, and dead-gateway detection
        with switch-over (`rfc1122.md` rows 87, 90, 101; RFC 1122 3.3.1.4).
  - [ ] Source routing stays dropped, by RFC 7126 (BCP 186): the owner (2026-12-13)
        takes a BCP as a valid reason to deviate. Reword `rfc1122.md` rows 62, 70 and
        127, `rfc791.md` row 11 and `rfc9293.md` MUST-52, MUST-53 and SHLD-24 to cite
        BCP 186 instead of decision 0022, and check that the drop is silent, as the BCP
        says.
  - [ ] `rfc5280.md` row 13: names compared by RFC 5280 7.1 (RFC 4518 preparation) in
        chain building, not byte for byte (decision 0046). Strict comparison rejects
        CAs that re-encode names, which is the compatibility case.
  - [ ] Reworded, not a deviation: `rfc1122.md` rows 48 and 49 (Source Quench), which
        RFC 6633 formally updates; their status cites it.
  - [ ] Decisions 0022 and 0046 amended to say these deviations are withdrawn.
- [ ] External test evidence (`plan/rules.md`, GAP-35 to GAP-37), as catch-up for the
      libraries declared since M1:
  - [ ] The baseline: a table of what is tested against which peer today
        (`research/protocols/peers.md`), filled in from the tests. It is a reading task,
        and it comes first.
  - [ ] packetdrill against `tcp` through TAP in the namespace lab.
    - [ ] Claude's reading (`research/protocols/test-suites.md`, section 1): packetdrill
          also loads a shared object implementing its `packetdrill_interface`
          (so_testing.h) to test a user-space stack, which fits the sans-I/O `tcp`
          better than TAP; the scripts are Linux's selftests (187 files) and Google's
          gtests/net/tcp, each passing or listed with its reason (Linux defaults).
  - [ ] Surveys and behaviour checklists:
    - TCP/IP: Linux selftests and packetdrill scripts, FreeBSD, lwIP, smoltcp, gVisor;
    - DHCP and DNS: dnsmasq, Kea, systemd-networkd and resolved, Avahi, Unbound;
    - HTTP/1.1: curl, nginx, hyper, Go's `net/http`;
    - filesystems: the FAT tests of Linux, FreeBSD and FatFs.
    - [ ] Claude's reading (`research/protocols/test-suites.md`, section 5): fsck.fat
          (dosfstools) and fsck.exfat (exfatprogs) as oracles over every image `fat`
          and `exfat` write in their tests; no conformance suite exists for either.
  - [ ] An HTTP/1.1 probing suite for smuggling and malformed input, and `wrk` and `ab`
        as load peers.
    - [ ] Claude's reading (`research/protocols/test-suites.md`, section 3): Http11Probe
          (MIT, 215 cases scored against RFC 9110 and 9112, smuggling among them) is the
          maintained suite, against `http_hello` and hello-web; HTTP Garden's
          differential runs for `examples/reverse-proxy` and phase 12f's proxies.
  - [ ] The TAHI IPv6 conformance suite.
    - [ ] Claude's reading (`research/protocols/test-suites.md`, section 1): the IPv6
          Ready Logo's Phase-2 test specifications (Core Protocols, MLDv2 and the DHCPv6
          client section) as the checklist, each host case a matrix row and a test;
          TAHI's tool runs on FreeBSD and is unmaintained, so the specifications come
          first.
  - [ ] Apple's Bonjour conformance test. Blocked: it needs a Mac on an isolated link,
        and the project has none (kept here, split from TAHI, decided by Claude under the
        owner's 2026-12-22 delegation; the owner is told). Until then mDNS's evidence is
        Avahi as peer and rival.
  - [ ] Claude's reading (`research/protocols/test-suites.md`, section 2): ISC's Forge
        against the DHCPv4 server below, when it lands; no suite tests a DHCP client.

  The evidence for `json`, `compress` and the browser harness is in
  [phase 12d](phase-12d-application-libraries.md).
- [ ] A minimal DHCPv4 server in `dhcp` (one pool, no relay, its own target), together
      with the optional gadget mode of 13b's DWC2 item, since a USB Ethernet gadget has
      to give the host an address (GAP-15). It would also let the lab stop borrowing
      dnsmasq. (Moved from 13g on 2026-12-14: a local-link service; it lands with 13f's
      DWC2 gadget item.)

### Carried over from phase 10

Moved word for word at phase 10's close (the owner, 2026-12-14;
`plan/reviews/2026-12-14-phase-closures.md`).

- From phase 10, "Carried from phase 9's review":
  - [x] Closed without a change (the PC lead, 2026-12-28), since it asks for no work.
        Hazards recorded, no fix possible in the design: two IPv6 reassembly slots an
        off-path sender can keep busy (P9V6-16). Surviving mutations shown unobservable
        through the API: TCP SYN to a joined multicast group (review M1), dns
        "cancelable send" on the native stack (P9A-16). P9R-10's spin cannot be mutated
        (the mutant hangs). `segmenting_tap_device` is in no composition yet (P9R-3).

### RFC 8305 and 6724 refinements (from phase 12h)

- From phase 12g, RFC 8305's racing (Happy Eyeballs v2) in the dual-stack dns::connector (the owner, 2026-12-22):
  - [ ] RFC 6724 6's rules 1 to 5, 7 and 9 (RFC 8305 4's MUST sorts by all ten)
        compare the source address each destination would use; no stream source
        gives it, so they are not applied (matrix row 8, partial). Each source
        would need a "source address for this destination" query (Linux: a
        connected UDP socket's getsockname; the native stack: its route and
        source selection).
  - [ ] Section 5's SHOULD that the resolver go on processing answers for 1 s
        after the connection, for its cache, is not done: a canceled lookup's
        socket closes at once (matrix row 14). It needs a lookup that outlives
        its caller, with the name copied.
  - [ ] Section 3.1: the resolver asks its servers in the order set, not IPv6
        first, and keeps at most three whatever their families (matrix rows 6
        and 7).
  - [ ] Section 7 (NAT64 and DNS64: detection, synthesis for IPv4 literals and
        broken AAAA records) is not done (matrix rows 19 to 21).
