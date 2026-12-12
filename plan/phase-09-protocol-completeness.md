# Phase 9: Protocol completeness

- [x] IPv6, ICMPv6, neighbor discovery, SLAAC, DHCPv6, PMTU discovery. Decision 0043.
      Steps: (A) codecs, done 2026-12-10 (`ip`: `ipv6.hpp`, `icmp6.hpp`,
      `ipv6_packet_fuzz`); (B) the stack's core, done 2026-12-10 (link-local and DAD,
      router discovery and SLAAC, ND with NUD, redirects, MLDv2, echo;
      `netstack_ipv6_test`); (C) UDP over IPv6 and `udp6_socket`, done 2026-12-10 (with port
      unreachable and parameter problem; `udp6_connect` and fragmentation later); (D) TCP over IPv6,
      `tcp6_listener`, `tcp6_stream`, done 2026-12-10 (stream contract over IPv6; SYN
      cookies and the indexed lookup followed 2026-12-11, item below); (E) ICMPv6 errors, Packet Too Big
      and path MTU, reassembly and output fragmentation: errors in and path MTU (RFC 8201)
      done 2026-12-10, output fragmentation and reassembly done 2026-12-10; (F) DHCPv6, done
      2026-12-10 (the `dhcp6` library: a stateful IA_NA client under M, an
      information-request client under O; `rfc8415.md`; each of 39 mutations killed;
      `dhcp6_message_fuzz`; partial: Release sent once, no Rapid Commit, Reconfigure, IA_PD
      or stored leases); RFC matrices for 8200, 4861, 4862, 4443, 3810, done 2026-12-10;
      `netstack_input6_fuzz` (1200 s clean). The matrices' partial and untested rows (about
      21 and 34; among them the multicast parameter problem for option action 10, a fixed
      DupAddrDetectTransmits, no random delay before a SLAAC address's DAD, no
      upper-layer reachability hints, no MLDv1 compatibility test) are carried as the item
      below.
- [x] IPv6 matrices' open rows (`rfc8200.md`, `rfc4443.md`, `rfc4861.md`, `rfc4862.md`,
      `rfc3810.md`: every `partial` and `untested` row), SYN cookies over IPv6, and the
      connection lookup by scan; each with the test that fails first. (Carried by Claude
      under the delegation, 2026-12-10.) Done 2026-12-11: no open row in the five matrices
      (one RFC 8200 row reworded: large fragmented packets are met where reassembly is
      configured, a pay-for-use profile choice); fixes include errors behind extension
      headers, RFC 5722 discard records, a resolution queue per neighbor with address
      unreachable on failure, round-robin routers, configurable DupAddrDetectTransmits,
      delayed solicited-node reports, MLDv2 current-state and source-specific answers, Router
      Alert required on queries, the MLDv1 timeout and mode-change cancellation; SYN cookies
      over IPv6; IPv6 connections in the 4-tuple index. Every mutant killed or shown
      equivalent (`netstack_ipv6_test`, 91 cases).
- [x] TCP: SACK, timestamps, ECN, RACK/TLP, CUBIC, pacing (window scaling, Nagle, delayed
      ACK and the SYN backlog policy land in phase 6b). Timestamps done 2026-12-10 (the
      item below). SACK done 2026-12-10 (decision 0042, `VTR_TCP_SACK`; RFC 2018 matrix;
      partial: RFC 6675's pipe estimate and rescue retransmission are not done, recovery
      keeps NewReno's window accounting). ECN done 2026-12-10 (`VTR_TCP_ECN`, accepted
      by default and requested by configuration; RFC 3168 matrix; partial: 6.1.2's
      one-segment-window rule). RACK-TLP done 2026-12-10 (`VTR_TCP_RACK`, following
      SACK; RFC 8985 matrix; partial: no adaptive reordering window, no TSecr test of a
      retransmission's ACK, a 16-record log). CUBIC done 2026-12-10 (`VTR_TCP_CUBIC`,
      off by default: Reno stays the default until CUBIC has run under the soak and
      interop tests; RFC 9438 matrix; partial: no HyStart++, no spurious-cut undo).
      Pacing done 2026-12-10 (`config::pacing`, off by default, Linux's 200%/120% of
      cwnd / SRTT; a runtime switch: its state is two instants; partial: fast and RACK
      retransmissions are not paced, and a segment the host could not send leaves the
      pacing time advanced by one interval).
- [x] TCP per-segment cost: a profile-guided pass (`tcp_bench`: timestamps and SACK add
      about 120 ns to a segment and its ACK, RACK 85 ns more, against 346 ns before them;
      `perf` is not permitted on the dev machine, so with callgrind). Done 2026-12-10:
      ring wrap without division, RACK's log not scanned for new data and compacted in
      one pass; 634 to 596 ns a segment, 16571 to 15238 ns per 64 KiB (tcp README; each
      change's mutation killed).
- [x] TCP timestamps and PAWS come first in this phase: until they exist, window shifts
      above 0 toward non-local peers are refused (phase 6c), so larger buffers and any
      use beyond a LAN wait on them. (Done 2026-12-10, decision 0042, proposed: RFC 7323
      3 to 5 with `VTR_TCP_TIMESTAMPS`, the default. Scaling is offered to every peer,
      and off-link a window above 64 KiB needs timestamps. `tcp_test` has the timestamps
      cases, each mutation killed; `tcp_test_no_timestamps` runs the build without them;
      the RFC 7323 matrix covers rows 16 to 27.)
- [x] TCP: SYN cookies (possible once timestamps carry the window scale); UDP sockets matched by address as well as
      port; IPv4 output fragmentation for datagrams over the MTU. SYN cookies done
      2026-12-10 (RFC 4987 3.6, `stack_config::syn_cookies`, on by default, in place of
      evicting; the options in the SYN-ACK's TSval; each mutation killed; partial: the
      cookie's ISN does not follow RFC 6528's clock, and a cookie aliases after 32
      periods (34 min), a replayed ACK then needing the same client ISN and MAC). UDP by
      address done 2026-12-10 (`udp_connect`: the four-tuple first, then the port's
      unconnected socket, for datagrams and ICMP errors; each mutation killed; untested:
      `udp_connect` failing when every ephemeral port is taken, which needs 16384
      sockets and connections). Output fragmentation done 2026-12-10
      (`send_ipv4_fragments`: UDP over the path MTU, by default, and echo replies, which
      were truncated; `set_dont_fragment` refuses instead; each mutation killed; device
      MTUs above 1500 clamped, jumbo frames not supported).
- IPv4 PMTU discovery moved to phase 6c (owner, 2026-12-07); IPv6 PMTU discovery stays
  here with IPv6.
- [x] `dns`: asynchronous client and caching resolver; mDNS over IPv6, AAAA records and
      DNS-SD (the M1 responder answers A only, so the HTTP service cannot be browsed).
      With it, `ntp` servers given by name, re-resolved no faster than the TTL (RFC 4330
      10.6 and 10.7, `rfc4330.md` row 21).
      - [x] Resolver (2026-12-10): new library `dns` (0.1.0) with the RFC 1035 codec moved
        from `mdns`; `dns::resolver`, a stub resolver for A and AAAA with a cache, RFC
        5452's checks (random ID, a fresh port per query, the question echoed, the
        server's endpoint), server failover on SERVFAIL, REFUSED and truncation,
        doubling timeouts, CNAME chains, negative caching (RFC 2308). 16 tests; 23 of 24
        mutants killed (the survivor, an unreachable receive-side no-buffer wait, is in
        the README's hazards). No TCP, EDNS or DNSSEC (README "Not supported").
      - [x] NTP by name (2026-12-10): `ntp::client::run_named` with `dns::named_endpoint`,
        looked up again only when the TTL ends; `rfc4330.md` row 21 met.
        `named_endpoint` over IPv6 (AAAA, a dual-stack socket) tested 2026-12-11.
      - [x] mDNS over IPv6 and AAAA records (2026-12-10, decision 0044 step 1): the
        responder over a dual-stack `udp6_socket` owns A and up to 4 AAAA records, both
        groups, 6.2 additional records, per-record known answers and rate limits, the
        sorted tie-break, per-family goodbyes; `mdns6_test` (13 cases), every mutant
        killed but one equivalent. Found and fixed on the way: the stack dropped its
        neighbor advertisement to a solicitor outside its on-link prefixes (RFC 4861
        7.2.4). partial: a rival's probe records other than A and AAAA are not compared.
      - [x] DNS-SD in the responder (2026-12-10, decision 0044 step 2): `MaxServices`
        instances (up to 8) with PTR, SRV, TXT and the type enumeration, probed and
        announced with the host, RFC 6763 12 additional records, the shared-PTR answer
        delay, instance renames and tie-break, validated labels, types and TXT, a size
        bound per pool buffer; `mdns_sd_test` (16 cases), every mutant killed but one
        equivalent; new matrix `rfc6763.md`. The M1 web app advertises `_http._tcp`:
        the twin browses it through its faults and Avahi's `avahi-browse -r` resolves
        it on all three compositions (`interop_*`).
- [x] DHCP: interface MTU (option 26), classless static routes (option 121), long
      options (RFC 3396). Done 2026-12-10: every option read as the join of its
      instances; option 26 bounds the stack's interface MTU (576 to the device's; live
      connections resized); option 121 fills a route table in the stack (longest prefix,
      on-link routes; 4 by default, more counted) and replaces option 3; matrices
      `rfc3396.md`, `rfc3442.md`. Each mutation killed but one: removing the width check
      (over 32) gives undefined behavior (a 5-octet destination, a negative shift) that
      happens to reject the route, so no test can tell.
- [x] virtio-net: mergeable receive buffers, TSO/GSO, indirect descriptors (those not
      adopted in phase 6c); PCI configuration through ECAM (MCFG). Done 2026-12-11:
      ECAM from the MCFG (`pci_config_qemu`, `pci_config_nomcfg_qemu`); MRG_RXBUF and
      INDIRECT_DESC, on by default (ring capacity doubled; measured within noise, see the
      virtio README); TCP segmentation offload end to end: the TCP sender's bursts, the
      stack's `use_segmentation` over IPv4 and IPv6, `io::segmenting_packet_device`, a
      simulated offload device and the software segmenter (`netstack_tso_test`, fuzz
      target `netstack_segmentation_fuzz`), virtio HOST_TSO4/6 with the register model
      checking 5.1.6.2.1 (matrix rows 42 to 45), and `interop_uefi` checking QEMU cuts
      the frames and the data survives netem; chargen +16%. Every mutation killed but the
      equivalents named in the commits. GUEST_TSO (receive coalescing) not adopted,
      decided by Claude under the delegation: it would make every receive lease 64 KiB
      against the profile's 2 KiB pools, and upload already matches download (README).
- [x] Per-core connection lookup and flow steering with multiqueue VirtIO. Done
      2026-12-11: one `net::stack` per core over its own queue pair, all with one
      address, each owning and looking up its own connections; `vtr/net/steering.hpp`
      classifies each frame (service flows by a keyed hash, ephemeral ports by port %
      cores with `stack_config::flow_share` keeping each stack in its share, ICMP errors
      by the quoted flow, address resolution to every core, fragments by addresses,
      fragmented TCP dropped) and `net::steered_receive_loop` hands a frame to its owner
      (`netstack_steering_test`: crafted frames, and four stacks on one address with
      every frame on a random queue; fuzz target `netstack_steering_fuzz`, 46 million
      runs clean). The composition `examples/multiqueue-http` (inboxes rung by
      inter-processor interrupts): `mq_http_sim`, whose lossy runs send exactly the
      resets of a control with every frame on its owner's queue, and `mq_http_uefi` on
      x86-64 and AArch64 (96 of 96 fetches over four cores, wrk 111k req/s under KVM).
      Every mutation killed (the start barrier by `mq_http_uefi`) but one equivalent:
      the inbox recheck before sleeping cannot race in the one-thread twin. Decided by Claude under the delegation: fragmented TCP is dropped rather
      than reassembled before steering (README of the example, top of `steering.hpp`).
      Fixed 2026-12-12: `mq_http_uefi_more_pairs` failed about one run in six ("fetch:
      no answer (ConnectionResetError) after 90 bytes", resets on one core). Not
      steering: the host's 32 fetches at once, hashed over two cores of 16 HTTP
      connections, put more than 16 on one core, whose accept loop wrote the 503 (90
      bytes) and closed with the request unread, a reset (RFC 9293 3.10.4); with every
      served connection writing, the response pool (one per connection) had no buffer
      for the 503 either. Each core now closes up to 16 rejections at once gracefully
      (`lingering_rejections`, a response buffer each, stack slots 48), the image
      prints each core's rejections and the test retries a 503 after its Retry-After.
      `mq_http_sim` "two cores, more fetches at once than they serve" (48 fetches on
      two cores, seeds 11 and 12, and 13 and 15 over a reordering link against the
      owner-queue control) fails without either part (`tools/mutate.py`, both killed).
      The hypotheses of a steering or inbox-ordering fault were ruled out: the image's
      served count equals the host's answered count (the cut-off fetches never reached
      the handler), and the reordering runs reset exactly as the control does.
- [x] Differential testing against Linux across the extended feature set (the M1 feature
      set is covered in phase 6c). Done 2026-12-11: `tcp_differential_netns` runs every
      scenario over IPv4 and IPv6 (fd00::/64 on vtrtap0, `run_in_netns.py --addr6`), and
      gains timestamps and their echo, PAWS, SACK blocks, ECN setup, CE and CWR, ECT on
      data and not on its retransmission: 25 scenarios, each in both families. One
      difference found and fixed: Linux sends D-SACKs (RFC 2883), now the native receiver
      does too (`tcp_test` "D-SACK:", RFC 2018 matrix rows 15 to 17; every mutation
      killed but one equivalent). Scope, decided by Claude under the delegation: what a
      segment draws is compared; congestion control, RACK-TLP and pacing, whose timing
      legitimately differs from Linux's, stay with the simulator tests.
- [x] `http` client and gateway, from the phase 8 matrix (`rfc9112.md`, rows 36, 48, 51;
      moved here by Claude under the 2026-12-09 delegation): a user agent replaces an
      obs-fold in a response with SP instead of refusing it (RFC 9112 5.2, MUST; the
      parser's views must be rewritable in place); tests through a raw-socket peer that
      the reverse proxy drops `Connection` and the fields it lists, in both directions,
      and answers a malformed upstream response with 502 and closes upstream. (Done
      2026-12-10: `response_parser::feed_unfolding`, which the client uses; the
      `reverse_proxy_sim` cases for the response-side filter, the malformed response and
      an upstream body cut short; rows 36, 48 and 51 met, every mutation killed.)
- [x] `multicore-http` tails, from the phase 8 rerun (`research/benchmarks/m2.md`): at 8
      connections on 4 executors vtr serves 184k req/s with a p99 of 804 µs against
      epoll's 218k and 109 µs, and its p99 at 64 and 256 connections is 1.4 to 2.3 times
      epoll's; oversubscribed (8 executors sharing the threads with wrk) it serves 18 to
      20% less. Profile both, fix what is in vtr, and rerun. Done 2026-12-11 as far as
      this machine allows (`m2.md`, "Phase 9 follow-up"): nine runs per row show the
      tail is mostly the shared machine's (epoll's own p99 ranges 53 µs to 2.37 ms; vtr's
      best runs match it); what is vtr's is about 3 µs a request at low concurrency
      (p50 34 against 31 µs), not system calls (0.93 `io_uring_enter` a request).
      COOP_TASKRUN and a pre-sleep spin were tried and rejected. Nothing could profile it
      here (`perf` closed, callgrind hangs on io_uring), so the 3 µs and the
      oversubscribed 18 to 20% move to phase 14, where cloud hosts give `perf`: moved by
      Claude under the delegation.
- [x] Findings of the M3 reviews not fixed in phase 8 (carried by Claude under the
      2026-12-09 delegation), each with the test that fails first:
      - Networking (`plan/reviews/2026-12-09-m3-net.md`): M3N-7 `write_all_gather`'s
        range-by-range fallback untested (done 2026-12-10: the fallback writes each range
        in place and advances the table by every partial write, so on an error it stands
        exactly past what was sent; contract cases `gather_sends_plain` and
        `gather_shutdown_plain` on all three backends, and "write_all_gather without
        write_gather: partial writes and an error"); M3N-9 the rest: the twins' failure paths
        (hosted client, `sntp-tool`'s step-back reset) (done 2026-12-10:
        `hosted_http_client_sim` "a server that never answers fails the exchange at its
        timeout", and `sntp_sim`'s step back made 60 s so the reset is needed; both
        mutations killed); M3N-10 the multicore twin's failing-doorbell case cannot tell
        a backoff from a spin (done 2026-12-10: "a bell that keeps failing is backed off,
        not spun on" bounds failures by elapsed virtual milliseconds; the spin mutant
        dies); M3N-11 a chunked
        `write_borrowed` holds a whole response buffer (done 2026-12-10: one buffer per
        borrowed chunk, as the size line took before the gather; the unreachable fallback
        that took a second while holding the first is gone, every response buffer having
        the head room for the table (`static_assert`); "a borrowed chunk needs one
        response buffer"); M3N-12 the NEON scans have run
        only under qemu-user (to phase 15 if no Arm host is found before; moved there by
        Claude under the delegation, 2026-12-10: no Arm host is available, and the
        agreement tests are the most emulation can give); the uring
        gather's `MSG_WAITALL` mutation survives (loopback takes 256 KiB in one send:
        a test needs a small socket buffer; done 2026-12-10: `uring_test` "with 4 KiB
        socket buffers" cases, which kill the gather's and the owned send's
        `MSG_WAITALL` mutations); the reverse proxy's response-side Connection filter
        is untested (done 2026-12-10, with the `http` item above).
      - Architecture (`plan/reviews/2026-12-09-m3-arch.md`): M3A-3 `link_changed` shuts
        pairs down from core 0 while other cores use them; M3A-4 a late core-start answer
        is taken by the next core; M3A-5 duplicate MADT entries start a core twice; M3A-6
        no cross-core wakeup (IPI or SGI) on the no-OS platforms, cross-core waits poll;
        M3A-7 the tests the report lists that pass without their behaviour; M3A-8 an
        AArch64 secondary's exception-stack overflow loops; M3A-9 started cores' stacks
        not identity mapped while DMA assumes they are; M3A-10 dropped interrupts not
        counted; M3A-11 register types that misstate the hardware. Done 2026-12-10:
        M3A-4 (each started x86 core has its own start word, waiting → answered → go or
        waiting → abandoned, so a late answer halts; checked by `smp_qemu` and
        `smp_short_qemu`; untested: a late answer cannot be produced under KVM), M3A-5
        (`acpi::tables::processor_ids`, "processor_ids lists each enabled id once"), M3A-8
        (the first SP_EL1 exception restarts the exception stack: `a64_handler_stack_qemu`),
        M3A-9 (`identity_dma` and `noncoherent_dma` stop at `stack_window`: `a64_dma_qemu`;
        the walk-split half is with M3A-7), M3A-10 (`gic::take_pending` counts foreign
        SPIs: "take_pending sorts timer, own lines and foreign SPIs"), M3A-11 (`get` refused
        on a read-clear register, `regs_refused_9`; GICC_IAR is `rc`, the CMSDK timer's
        INTSTATUS `w1c`). M3A-7 done 2026-12-10: the idle wait with a line pending
        returns at once (`tick_demo_qemu`, `a64_tick_demo_qemu`, `cm_constrained_qemu`;
        each platform's mutation killed); `a64_simd_qemu` keeps v0-v31, FPCR and FPSR
        across three interrupts (entry now resets FPCR and FPSR for handlers, so their
        restore is required; deleting a vector register's restore stays undetectable
        while no handler uses one); the page-table split keeps each block's output
        address ("splits it and keeps the rest" checks `translate`, and a window block
        split keeps its target: M3A-9's second half); the Cortex-M time base now first
        passes zero 0.25 s in, so every `cm_constrained_qemu` run takes a wrap; the
        devicetree name terminator ("malformed blobs are refused"). M3A-3 done
        2026-12-10: with several pairs `link_changed` resets the device, releases pair 0
        and sets a stop flag; each pair releases its own buffers at its next poll
        (`virtio_test` "each releasing its own", clean under TSan; one pair unchanged).
        M3A-6 done 2026-12-10: `platform::interrupt_core(core, line)` on both no-OS
        platforms (x86: a fixed IPI by APIC id; AArch64: the target core's v2m SPI set
        pending, chosen over SGIs so a line means one thing everywhere); with
        `sync::wake_flag` and an interrupt line's latch it is the native doorbell, the
        third beside `uring::doorbell` and the simulator's; `smp_doorbell_qemu` and
        `a64_smp_doorbell_qemu` pass 2000 round trips with no timer (removing the IPI or
        the SPI write hangs them); `mq_echo_uefi` stops by doorbell instead of a 20 ms
        poll.
      - Time and numerics (`plan/reviews/2026-12-09-m3-time.md`): M3T-4 a receiver that
        labels every edge a second late gets one accepted after ~1.1e4 s; M3T-5 the
        flicker-PM EDF untested and up to 2x from SP 1065 at large m; M3T-6 to M3T-9 the
        phase-8 fixes whose mutations survive (NM-12 both halves, NM-3's anchor, NM-4's
        NaN, `tick_scale`'s `tick_mult`); M3T-10 the incomplete-gamma accuracy rows
        untested; M3T-11 `telemetry::accumulate` sums ADEV gauges across cores; M3T-13
        `edf_greenhall` linear in m; M3T-14, M3T-15, M3T-17, M3T-18 `atan2` at 1.39 ulp
        against the claimed 1 and the README's mixed ulp counts, `expm1(-0)`, the HLG
        400 cd/m^2 step, NaN through `pq_eotf` and `hlg_ootf`; M3T-2's remainder, a
        subnormal a gives NaN in the gamma series; M3T-1's remainder, aging learned as
        tempco during a swing (the regression has no aging term; with phase 13's GPSDO
        work). The report's search harnesses were scratch files: rebuild them from its
        repros into the libraries' tests. Done 2026-12-10: M3T-2's remainder (a
        subnormal a: P 1, Q 0), M3T-8 (`gamma_q(1e16, 1e16 + 2)`), M3T-9 (`to_ticks` at
        25,000,007 Hz and others), M3T-10 (`gamma_reference.inc`, 167 mpmath rows; the
        near-transition row restated from 1e-15 to its measured 2.9e-14), M3T-14 (one
        metric, stated), M3T-15, M3T-17, M3T-18; each mutation killed. Then M3T-4
        (a relabel streak stays refused, `refused()`), M3T-5 (flicker PM's convention
        stated and checked against SP 1065 to m = 16), M3T-6 (a reacquire with a 2e-10
        rate change and a second step: both NM-12 mutations killed), M3T-7 (a clock
        1e-5 off for 1e5 edges), M3T-11 (documented in both headers), M3T-12 (already
        64-bit), M3T-13 (graded blocks past 4096 lags: within 0.05%, 5 ms at m = 1e8).
        M3T-1's remainder moved to phase 13 with the GPSDO work (Claude, under the
        delegation, 2026-12-10).
- [x] Open items of the `rp2350-riscv` ad-hoc branch (`plan/adhoc/rp2350-riscv.md`,
      merged 2026-12-10 as 0258e7f at the owner's request; decision 0041 proposed):
      - `adversarial-review` of `hal/riscv` and `platforms/riscv32-virt` (untested by
        review). Done 2026-12-10: `plan/reviews/2026-12-10-riscv.md`, findings RV-1 to
        RV-9, fixed in the items below.
      - [x] RV-1: without semihosting, exit and panic re-trap on the `ebreak` and loop,
        alternating stacks into the page region; an image run without semihosting must halt.
        Done: the trap recognizes the exit's breakpoint and a nested report, and halts
        (`rv_halt_qemu`, `rv_overflow_halt_qemu`, `rv_frames_halt_qemu`, `qemu_run.py
        --halts`).
      - [x] RV-2: the PLIC handler completes a masked source, which a conforming PLIC
        ignores; complete first. Done differently: a routed source stays claimed and
        `enable_line` completes it, so enable bits never change; `rv_plic_qemu` shows the
        held claim with a second edge and the enable bit set throughout. A stray source is
        completed, then disabled; that order is not observable on QEMU (it accepts either),
        so it rests on the specification's text (no register model was built: the order
        is two adjacent stores, read in the code).
      - [x] RV-3: the idle wait's interrupt mask between the check and the WFI is untested.
        Done: `rv_idle_mask_order` reads the order from the code (QEMU's TCG takes
        interrupts only between translation blocks, so no run reaches the window).
      - [x] RV-4, RV-6: the guard's extent and a load fault in it are untested. Done:
        `rv_guard_top_qemu`, `rv_guard_load_qemu`.
      - [x] RV-5: claim draining, the threshold and `enable_line`'s mask are untested.
        Done: the threshold starts at 1 and a stray source fires in `rv_plic_qemu`;
        `enable_line` is one store now (no mask needed). Draining after the first claim
        is not observable (one more trap), recorded in the README.
      - [x] RV-7: a line before the sink is set stays masked; `plic::setup` does not check
        that device lines follow the software lines. Done: both panic
        (`rv_plic_no_sink_qemu`, `rv_plic_overlap_qemu`).
      - [x] RV-8: `_start` does not park harts other than 0. Done (`rv_smp2_qemu`).
      - [x] RV-9: `hal/riscv` README hazards, decision 0041 and the branch plan disagree
        with the code. Done.
      - External interrupts: QEMU's PLIC, and Xh3irq on the chip (`partial: no device
        lines`; the interrupt lines are software lines only). PLIC done 2026-12-10
        (`hal/riscv` `plic.hpp`: claim, mask, complete, raise; the driver unmasks;
        `rv_plic_qemu` drives the goldfish RTC's alarm; each mutation killed, the masking
        by its enable bit since QEMU's PLIC does not re-forward a held level). Xh3irq
        moved to phase 13b (a CSR model) by Claude under the delegation: QEMU does not
        model it.
      - `platforms/mps2-an505`'s constrained demo does not check that the idle wait
        sleeps; `rv_constrained_qemu` does (timer interrupts and a bounded number of
        idle waits). Done 2026-12-10: `cm_constrained_qemu` checks the same (at least 7
        timer interrupts, 7 to 64 idle waits); removing the `wfi` fails it.
- [x] Open items of the `coro-alloc` ad-hoc branch (`plan/adhoc/coro-alloc.md`, merged
      2026-12-09; the allocator family and frames by type, decision 0040, accepted 2026-12-10), each
      with the test that fails first. From its review
      (`plan/reviews/2026-12-09-coro-alloc.md`): CA-1 (done 2026-12-10: `max_request`,
      "family: a size near SIZE_MAX fails at every allocator"); CA-3 (done 2026-12-10: the pool's
      per-CPU state is in an inline namespace named after `VTR_ALLOC_MAX_CPUS` and
      `VTR_ALLOC_CPU_CHUNK_BYTES`, and freestanding code refers to a configuration symbol
      only the platform runtime defines, so a mismatched translation unit fails to link;
      test `alloc_config_mismatch_link`); CA-4 (done 2026-12-10: single-CPU
      builds have no allocator atomics, an unsynchronized system page heap and no inbox,
      which both runtimes assert; the count is per build, so the single-core x86 profile is
      the `kvm-x86_64-1core` preset (the owner's choice, `VTR_MAX_CORES=1`, in CI), whose
      web app `m1_footprint_uefi_1core` checks has atomic instructions only in the
      interrupt handoff); CA-5 (done 2026-12-10:
      `default_pool::prepare_cpu` before each core starts, `smp_short_qemu` and
      `a64_smp_short_qemu`); CA-6 and CA-7 (done
      2026-12-10: the interrupt-safety and abandoned-inbox hazards in the README); CA-8 (done 2026-12-10: the page
      heap's A-B-A, small default-pool frames, and each loop's frame reuse in http, dhcp,
      mdns and ntp, every mutant killed); CA-9 (done 2026-12-10:
      `from_std<std::allocator>` asks for the exact size and alignment, "family: from_std
      over std::allocator does not over-allocate"); CA-10 (done 2026-12-10: the frame
      operators, the default pool's allocate and deallocate and the bucket index always
      inlined, so the bucket is a constant in each coroutine; `m1_footprint_uefi` forbids
      the out-of-line symbols; the image's text 4 KiB smaller); CA-11 to CA-14 (done 2026-12-10: the no-atomics claims, the platform
      frame counters and the x86-64 README's retired hooks, the adapters' by-value A,
      decision 0018's status note). Also: `core-cache` and the
      default pool's per-CPU state are two answers to per-core caches with remote frees
      (done 2026-12-10, decided by Claude under the delegation: neither replaces the
      other; the default pool is the default, and `core-cache` is the bounded, per-region
      heap; decision 0040's Consequences and its README say when to choose it);
      `a64_dma_qemu` timed out once at 175 s under load (not reproduced in 25 runs; in
      this phase `a64_stack_overflow_qemu` once hung in firmware before the image ran
      and passed alone. Both are TCG under load, not the image; the hal/aarch64 README
      lists them as known flakes).
- [x] Phase 9 adversarial review (2026-12-11), five fresh-session reports:
      `plan/reviews/2026-12-11-p9-rules.md` (P9R-1 to 18), `-p9-tcp.md` (P9T-1 to 12),
      `-p9-devices.md` (P9D-1 to 13), `-p9-apps.md` (P9A-1 to 19), `-p9-ipv6.md` (P9V6-1
      to 20). Every finding was fixed with a test that fails without it, or closed (a
      mutation killed), on four branches merged 2026-12-11 (merges a44396e, d9933f1,
      6064e0d, bb55709). Not fixed here, carried into phase 10 by Claude under the
      delegation: the items under "Carried from phase 9" there.
