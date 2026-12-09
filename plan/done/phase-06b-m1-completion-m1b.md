# Phase 6b: M1 completion (M1b)

Goal: finish every library on the M1 path to the release criteria for the M1 scope, close
the post-M1 review findings, and measure and improve performance, without widening the
scope (no IPv6, TLS, multicore or HTTP client). Exit criteria are the M1b definition in
[milestones.md](../milestones.md#m1b-definition).
Work items are grouped by theme; the order inside a group is the suggested order.

Gates and tooling
- [x] `tools/check-release`: reads the build manifest and fails a library that lacks a
      standalone build, tests, a benchmark target, a fuzz target (where its README declares
      untrusted input), a standalone example, the README sections (status, ownership,
      not supported, verification) or a footprint gate. Runs in CI.
      `tools/ci.sh release` (the native-qemu job), over all 26 libraries and the platform.
      Every library gained what it lacked: examples that run as tests with a consumer
      footprint gate each (`vtr_example(... RUN FOOTPRINT)`), benchmarks with numbers in
      the READMEs, and fuzz targets for ACPI tables and PCI configuration space (which
      found a read past the mapped RSDP and an exponential bus rescan).
- [x] Code coverage for the M1-path libraries (`llvm-cov` over the linux-clang tests and
      fuzz corpora), reported per library; uncovered error paths get tests or a reason.
      Done 2026-12-07: `tools/coverage/coverage.py` (preset `linux-coverage`), report and
      reasons in `research/coverage.md`; 92.7% of lines.
- [x] CI runs `tools/check.py lint` on changed files for every push, and a scheduled job
      runs the long fuzz campaign, the simulated soak and the impairment matrix. Done
      2026-12-07: the `lint` job of `.github/workflows/ci.yml` (`check.py lint --base`)
      and the nightly `.github/workflows/scheduled.yml`.
- [x] Decision record for M1b scope: what was pulled forward from phases 7 and 9, what
      stays deferred and why (supersedes the policy parts of decision 0019 it changes).

Entropy and secrets
- [x] `random` (portable contract plus implementations): RDSEED with RDRAND fallback and
      health checks on x86-64 bare metal, `getrandom` on Linux, a seeded generator in the
      simulator; one contract suite for all three. Decision record.
- [x] Keyed PRF for TCP ISNs (RFC 6528), SipHash-2-4 in `core` or `random`, also used to
      key connection and neighbor table hashing; closes the decision 0019 deviation.
- [x] Every secret and seed from the entropy source, with no config default: ISN key,
      DHCP xid, DHCP retransmission jitter, mDNS probe delay and tie-break data, ephemeral
      port selection (RFC 6056).

Network stack completeness (the M1 subset, to requirement level)
- [x] IPv4 fragment reassembly with bounded memory, a per-datagram timeout and
      overlap rejection (RFC 1122 3.3.2 requires reassembly; RFC 5722-style handling of
      overlaps); replaces drop-and-count.
- [x] ICMP: generate port unreachable for UDP and protocol unreachable, rate-limited;
      deliver received ICMP errors to UDP and TCP (soft errors, RFC 1122 4.2.3.9; RFC 5927
      checks against forged errors).
- [x] IGMPv2 leave on group exit; ongoing address defense after configuration (RFC 5227
      section 2.4).
- [x] IPv4 options: parse and validate, ignore unknown ones correctly, never forward.
- [x] TCP: Nagle and delayed ACK as the default with per-socket opt-out (RFC 1122
      4.2.3.2 and 4.2.3.4), window scaling (RFC 7323; the 64 KiB window caps throughput),
      challenge ACK rate limiting (RFC 5961 section 7), urgent data handled per RFC 9293
      (passed inline or rejected, not silently dropped), keep-alive, a SYN backlog policy
      under flood (bounded, with SYN cookies or explicit drop, decided by record).
- [x] DHCPv4: option overload (52), RELEASE on orderly shutdown, INIT-REBOOT when the
      composition supplies lease storage (the TAP build; the image keeps the lease across
      link loss only), a link-down and link-up path that re-verifies the lease.
- [x] mDNS: random initial probe delay (RFC 6762 8.1), goodbye packets on shutdown and
      rename (10.1), NSEC negative answers for AAAA and other types we do not have (6.1),
      conflict detection after probing (9), probe and rename under simultaneous-start tests.
- [x] Compliance matrices for RFC 791, 792, 826, 1112/2236, 1122, 768, 9293, 6298, 5681,
      6582, 5961, 6528, 7323, 5227, 2131, 2132, 1035, 6762, 9110 and 9112 (M1 subset), each
      requirement mapped to code and a test, in `research/protocols/compliance/`. Done
      2026-12-07, with RFC 6056, IEEE 802.3 and VIRTIO 1.2 too (every register row); the
      gaps they found were fixed (listed in the compliance README) and the unmet SHOULDs
      recorded in decision 0022.

HTTP (pulled from phases 5 and 7)
- [x] Streaming request and response bodies with backpressure, so bodies need not fit the
      connection buffer.
- [x] Retain, detach and forward on borrowed views, with retention budgets that charge
      backing capacity.
- [x] Trailers exposed to handlers; `Date` omitted by design on clockless compositions
      (RFC 9110 6.6.1) and sent where a wall clock exists.
- [x] SIMD fast paths for the head parser on x86-64, with the portable path kept and both
      fuzzed differentially.

virtio and platform
- [x] virtio-net event index (VIRTIO_F_EVENT_IDX) and checksum offload in both directions
      (VIRTIO_NET_F_CSUM, GUEST_CSUM), negotiated, with the software path kept.
- [x] Driver and stack link-state handling (VIRTIO_NET_F_STATUS): carrier loss and return
      reach DHCP.
- [x] Per-poll work proportional to events, not to slot counts (interrupt waiters,
      stack timers and connection tables), checked by a benchmark that scales slots.

Testing
- [x] Simulated M1 composition: `examples/web-app` against the simulator (native stack,
      simulated virtio device, simulated DHCP server and clients), in ctest, meeting item 4
      of the M1b definition.
- [x] Integration tests now missing in the simulator: HTTP over the native TCP, virtio
      device feeding the stack, DHCP and mDNS through link flaps.
- [x] Fuzz targets with seed corpora: DNS codec, DHCP parser, ARP, Ethernet/IPv4/ICMP/UDP
      through stack input, a stateful TCP target (segment sequences against one
      connection), the virtio used ring, the chunked decoder alone; campaign results
      recorded.
      Eight targets (ARP and the IPv4 family through `netstack_input_fuzz`). One CPU-hour
      each on 2026-12-07, all clean, with the merged corpora committed and replayed by the
      `*_fuzz_replay` tests: `tools/fuzz/campaigns.md`, run with `tools/fuzz/campaign.py`.
- [x] Interoperability: a second DHCP server (Kea or BusyBox udhcpd), a second mDNS
      resolver (Avahi or systemd-resolved, inside the namespace), HTTP load generators
      (`wrk` or `h2load` in HTTP/1.1 mode, `ab`), the Linux TCP peer with SACK, timestamps and
      ECN toggled.
      Done in `examples/web-app/tests/interop_test.py` for all three compositions: udhcpd,
      Avahi, wrk, and the Linux peer's SACK, timestamps, ECN and window scaling toggled
      under chargen and discard bulk transfers. `ab` is not installed on the development
      machine (installing it needs root); curl and Python's `http.client` are the other
      HTTP clients.
- [x] Impairment matrix with `tc netem` in the namespace for the TAP and QEMU compositions.
      `interop_test.py --netem`: six rows, both directions (ingress through ifb).
- [x] Resource exhaustion: more clients than slots, pools empty, slowloris at scale, SYN
      flood; the composition degrades by refusing work and recovers afterwards.
      `m1_sim_exhaustion` (the simulated composition, `examples/web-app/README.md`).
- Deferred indefinitely by the owner (2026-12-07), not part of M1b: 24-hour soak of the
      bootable composition (item 7 of the M1b definition), with telemetry snapshots
      compared at start and end. `examples/web-app/tests/soak_test.py` exists; the
      longest run, on an image from before the compliance work, gave four hourly samples
      without errors before it was stopped.

Performance
- [x] Benchmarks with recorded baselines: TCP segment input and output, `net::stack`
      receive and transmit per packet, ARP and connection lookup, HTTP head parser and
      in-memory request round trip, DNS codec, virtio rx and tx, `uring` submission and
      completion. Done 2026-12-07: `tcp_bench`, `netstack_bench`, `http_bench`,
      `mdns_bench`, `virtio_bench`, `uring_bench` and the rest, baselines and machine in
      each library's README (`tools/bench/collect.py`).
- [x] End-to-end measurements for all three compositions: requests per second and latency
      percentiles under concurrency, bulk TCP throughput, boot-to-ready time; the Linux
      kernel stack on the same machine is the reference. Done 2026-12-07:
      `examples/web-app/tests/perf_test.py`, numbers in `examples/web-app/README.md`.
- [x] Decision record setting the M1b performance targets from those baselines (first
      cut of the benchmark commitments decision). Done 2026-12-07: decision 0023.
- [x] TCP send and receive without the ring copy where the consumer can take buffer
      slices (owned leases through the stream contract), measured. Done 2026-12-07:
      receive (16b689d); send via `io::owned_write_stream` in netstack, uring and the
      simulator with a shared contract case, used by HTTP and chargen; chargen on the
      image 62-142 to 283-410 MB/s, on TAP 192 to 267 MB/s.
- [x] Profile-guided fixes until the targets are met; each with before and after numbers
      in its commit. Done 2026-12-07: receive without the ring copy (16b689d), four TAP
      reads in flight (abaa945), TSC frequency from kvmclock (13cb0ea); every 0023 target
      met at load 5.9.

Observability
- [x] Counters for every M1-path library (drops by reason, retransmissions, timeouts,
      pool high-water marks) through `telemetry`, asserted in tests and dumped by all three
      compositions; an optional `/stats` route in the web app.
      `examples/web-app/report.hpp` and `report_net.hpp` list each library's counters;
      `app::counters()` reports the app's and the composition's. The image dumps them to
      serial every 30 s, and the Linux compositions to stderr on exit. `/stats` serves them
      where the composition sets `stats_route` (all four do). The stack now sums TCP
      retransmissions, RTO expiries and close reasons over all connections.
      `m1_sim_stats` and `netstack_test` assert them.

Documentation
- [x] Standards register, READMEs and decision records updated for everything above;
      status of each M1-path library raised from experimental where it meets the criteria.
      Done 2026-12-07: all 27 M1-path components (26 libraries and the platform) are
      preview 0.2.0 with a CHANGELOG.md; decision 0003 amended with the status levels
      (owner's choice), checked by `tools/check-release`.

Stays deferred, with reasons recorded in the M1b decision record: IPv6 and everything in
phase 9 not named above (SACK, timestamps, ECN, RACK/TLP, CUBIC, pacing, PMTU discovery,
DNS-SD, multiqueue); DHCP INFORM (no static configuration in M1); legacy and packed
virtqueues; TLS; multicore; the HTTP client; real hardware (phases 14 and 15).

Exit criteria: M1b reached (2026-12-07, with the soak deferred indefinitely by the
owner).
