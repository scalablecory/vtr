# Plan

This is the working roadmap for vtr. It is derived from the draft architecture proposal
(December 2026), which is itself not final: phase order, library names and scope are expected
to change as research and prototypes come in. Update it when they do.

This file is the index: status, ordering and milestones. The detail lives in [plan/](plan/):

- [plan/milestones.md](plan/milestones.md): the M1, M1b and M1c definitions and acceptance tests.
- [plan/rules.md](plan/rules.md): rules every phase must meet before it is marked done.
- `plan/phase-NN-*.md`: one file per phase, with its work items (checkboxes), decisions to
  close and exit criteria; linked from the status table.
- [plan/decisions-and-risks.md](plan/decisions-and-risks.md): open decisions and known risks.

When work lands, tick its checkbox in the phase file, update the phase's row below if its
status changed, and update the date here, all in the same commit.

Last updated: 2026-12-09 (M2 declared by Claude after `tools/ci.sh all` passed: the 27 M1-path components released at preview 0.4.0 with every README hazard in their release notes, the M2 definition written in plan/milestones.md, phase 7 done and phase 8 next with the carried findings first; phase 7: the adversarial review of the phase, four fresh-context reviews: HTTP request smuggling and response splitting, a core-cache out-of-bounds write, ntp timer-exhaustion and leap-second faults, a model-checker blind spot, overlapping memory-map descriptors, an unbounded firmware loop, limit arithmetic in paging and the TSC, and 11 check-deps bypasses fixed with failing-first tests; the rest carried to phase 8; decision 0030's comparison harnesses written and smoke-run (published runs carried); multicore on the host (one pinned executor per core, model-checked rings and wake flag, doorbells, SO_REUSEPORT; decision 0029); the `ntp-math` branch merged (the time/ area); SNTP (`ntp`) on its timebase, chrony interop both ways, ntpd interop open; the HTTP client, its examples, prepared requests and request buffering done; the carried 6c findings all fixed (uring cancels by key at close, UEFI MMIO mapped uncached by page, no pool calls after a failed ExitBootServices); libraries grouped into areas `core`, `io`, `net`, `platform` (decision 0024); the compile-time HAL done (decision 0025): host-OS code, the virtio driver and the UEFI platform's CPU and firmware code are in `hal/` (`linux`, `virtio`, `x86_64`, `uefi`), the platform is the composition root, `machine` concepts constrain virtio, and check-deps refuses OS and hardware headers or inline assembly elsewhere (running the entropy instructions on the host found a missing asm early-clobber); endpoints are address-family generic (decision 0026: an `io::endpoint` concept, `datagram_info<E>`, the contracts proven over a second family); write options are in the stream contract (decision 0027: flush, and a shutdown whose FIN rides on the last TCP segment; io_uring links the shutdown after the send); `net::stack` pays per protocol (TCP, reassembly and IGMP behind compile-time hooks, a UDP-only composition footprint-gated); prepared header sets and responses (decision 0028: a compile-time set is exactly its bytes, invalid fields fail to compile); telemetry has gauges and a stable text format; `topology` and `topology-linux` discover CPUs, caches and NUMA nodes; decisions 0025 to 0030 accepted by the owner; M1c declared, M1-path libraries at preview 0.3.0, phase 7 started (decision 0024 accepted; the 503-then-reset fixed with `lingering_rejections`); a second review pass over the runtime libraries found a shutdown use after free (now `exec::drain`, HTTP sends end at stop), `task_scope` join races and unsaturated time arithmetic, all fixed; UDP multicast defaults to TTL 1 (the owner declined the deviation) and a TTL of 0 is refused; phase 6c: the adversarial review's findings fixed: a receive loop that spun on a closed or failing device, a silent zero-window peer holding a connection (and turning off SYN eviction) forever, zero-window probes and FINs left unacknowledged, an unbounded virtio MAC read, DHCP broadcasting at loop rate on a double fault; the 503-then-reset and the bulk services' missing timeouts recorded as open; section 6 done: a coverage rerun (94.4% of lines), with forked test children's profiles now written, whose uncovered paths got tests in mDNS, netstack, HTTP and DHCP; the mDNS one found the responder claiming its name with no probe sent when its buffer pool was empty (fixed); section 7 done: the web-app performance table rerun at low load (every 0023 target holds) and the soak status stated, decision 0022's deviations each tested, stale comments and API hygiene fixed, every library README states its fixed limits, allocation, frames per operation and known hazards; exhaustion tests per pool, the transmit ring and the timer heap in the M1 twin, with "pool empty" and "timer heap full" columns in its fault matrix, which found blocked TCP output retried every millisecond while the shortage lasted (now backing off to 64 ms); TCP peer-behaviour tests for every exchange and a differential run against Linux's TCP through TAP, which found two TCP bugs (a lost SYN-ACK was not resent on the peer's repeated SYN; ACKs sent while retransmitting were numbered below the peer's window, so two retransmitting connections could time each other out); one behaviour per test case (sync, pools, time, udp and the TAP device fully covered; bundles split; contract suites run one test case per case), which exposed checks the bundles never made and two that passed by accident; the compliance check runs in CI; every compliance claim cites a test (`compliance.py check` ok), with about 150 new test cases, a virtio device that checks the driver-side rules in every test, and the subnet broadcast, which was dropped, now accepted; section 5 done: a performance baseline taken twice; the Internet checksum eight bytes at a time (five times faster); HTTP reads take one deadline per phase and chunked data moves with memmove; io_uring enters only when completions wait, TCP_NODELAY is the application's choice, the TAP reports its MTU; multishot I/O, registered descriptors, VirtIO ring capacity and the simulator's limits measured and recorded where not adopted; the first-fit heap shown off request paths; token benchmarks replaced and the harness reports medians; an HTTP lingering close that held two connection buffers was found and fixed on the way; section 4 done: the UEFI image runs on its own guarded stack with IST stacks for #DF, NMI and #MC, has page permissions (text RX, rodata RO, the rest NX, null unmapped) with page faults reported by kind, uses every conventional memory region with a composition-sized heap, shares one interrupt frame definition, and has a measured word-wise runtime; a TCP receive stall under reordering (out-of-order ranges past a full set were forgotten) was found and fixed on the way; section 3 done: coroutines destroyed after being woken are safe, loop budgets and stack table sizes are the composition's, test services only in test builds, virtio DEVICE_NEEDS_RESET watched, per-socket IP TTL with mDNS at 255, QU answers multicast when stale, no window scaling off-link until PAWS, an optional DHCP initial delay, no polling tasks (an idle image takes one timer wakeup per 30 s), executor contracts enforced, HTTP 503 over capacity; 2026-12-07: coroutine frames from bounded size-class pools; IPv4 path MTU discovery with black-hole detection; section 2 done: no retry loop spins on a failure, TCP output waits for frames and device room, deadlines that fail to arm are handled; section 1 done: every listed bug fixed with a test, including the TCP zero-window probe stall, unbounded Reno cwnd, the unbounded virtio reset wait and receive truncation; the code review after M1b found bugs and gaps in work marked done: phase 6c and milestone M1c added and next; "implemented" defined in plan/rules.md; precision time is now phase 13, clouds 14, and physical hardware 15, last; the owner reviewed decision 0022: IPv4 path MTU discovery and six smaller changes join phase 6c, slow-sender defence is scheduled in phase 12)

## Status

| Phase | Deliverable | Needs | Status |
|---|---|---|---|
| [0](plan/phase-00-foundations.md) | Foundations: decisions, process, build and QEMU test scaffolding | Host | Done |
| [1](plan/phase-01-core-primitives.md) | Buffers, allocation interfaces, I/O contracts, time, simulation | Host | Done |
| [2](plan/phase-02-executor-io-uring.md) | Cooperative executor, async synchronization and io_uring backend, single core | Host | Done |
| [3](plan/phase-03-native-boot.md) | Native boot on QEMU | QEMU | Done |
| [4](plan/phase-04-ipv4.md) | IPv4 network cores: Ethernet, ARP, IPv4, UDP, TCP, DHCPv4, mDNS | Host | Done |
| [5](plan/phase-05-http1.md) | HTTP/1.1 | Host | Done (streaming bodies and retain/detach/forward carried into phase 6b) |
| [6](plan/phase-06-virtio-web-app-m1.md) | VirtIO-net and the web application on QEMU and on Linux (**M1**) | Host, QEMU | Done |
| [6b](plan/phase-06b-m1-completion-m1b.md) | M1 completion: release criteria, review findings, performance (**M1b**) | Host, QEMU | Done as declared (24-hour soak deferred indefinitely by the owner); the review that followed found the gaps that are phase 6c |
| [6c](plan/phase-06c-m1-hardening-m1c.md) | M1 hardening: bugs, failure paths, half-built mechanisms, platform robustness, evidence for every compliance claim (**M1c**) | Host, QEMU | Done; M1c declared 2026-12-08 (by Claude, at the owner's direction). Two adversarial review passes; every finding fixed with a test or carried into phase 7. M1-path libraries are preview 0.3.0 |
| [7](plan/phase-07-multicore-m2.md) | Library areas and compile-time HAL, multicore executor, write options, HTTP client with prepared headers and buffering, SNTP, standalone library releases (**M2**) | Host | Done; M2 declared 2026-12-09 by Claude (the owner's delegation), open review findings and quiet-machine measurements carried to phase 8 (carried 6c findings fixed; library areas, telemetry, topology, the compile-time HAL, generic endpoints, write options, the `net::stack` split, prepared headers, buffering and the HTTP client done; decisions 0025 to 0030 accepted; client examples, SNTP, multicore, core caches, comparisons harnessed, the adversarial review run and its findings fixed or carried to phase 8; M1-path libraries released at preview 0.4.0) |
| [8](plan/phase-08-second-arch-m3.md) | Second architecture and a constrained no-heap profile, on QEMU (**M3**) | QEMU | Next (its first items are the findings carried from phase 7) |
| [9](plan/phase-09-protocol-completeness.md) | Protocol completeness: IPv6, full TCP feature set, DNS | Host, QEMU | Not started |
| [10](plan/phase-10-tls-m4.md) | Crypto, X.509, TLS (**M4**) | Host, QEMU | Not started |
| [11](plan/phase-11-http2-http3.md) | HTTP/2, QUIC, HTTP/3, connection pooling | Host, QEMU | Not started |
| [12](plan/phase-12-storage-operability.md) | Storage, filesystems, operability, hardening | Host, QEMU | Not started |
| [13](plan/phase-13-precision-time.md) | Precision time: NTP interleaved mode and NTPv5, PPS, GNSS, oscillator disciplining and statistics | Host, QEMU (hardware parts in 15) | Not started |
| [14](plan/phase-14-clouds.md) | Hyper-V, AWS, Azure | External hosts | Not started |
| [15](plan/phase-15-hardware.md) | Physical hardware, the final bring-up: RP2350, Raspberry Pi, ESP32, x86-64 bare metal, NICs | Hardware | Not started |

## No blocking on hardware

Phases 0 to 13 and milestones M1 to M4 need nothing but a development machine and QEMU
(phase 13's hardware verification is an item of phase 15).
Every exit criterion in those phases is checked by a test that runs in CI on emulated or
simulated devices.

Phases 14 and 15 depend on things that may not be available (a Hyper-V host, cloud accounts,
boards, NICs). Phase 15, physical hardware, is last: everything it brings up has already
run on QEMU, in the simulator or on a cloud host, and nothing in an earlier phase may wait
on it. Its items and phase 14's are independent and picked up as access allows. When a
design question can only be settled on real hardware (non-coherent DMA, real interrupt
timing), the earlier phase records the assumption and moves on; phase 15 verifies it.

## Ordering

Phases are not strictly sequential:

- Phase 3 (native boot) is independent of phases 4 and 5 (portable protocols, developed and
  tested on the host). They run in parallel and converge in phase 6.
- Linux with io_uring is a first-class target from phase 2, not a later port. Every I/O
  abstraction on the M1 path has a Linux implementation, a no-OS implementation and a
  simulated one before M1 is declared (see [plan/rules.md](plan/rules.md)), and Linux is
  where most development and debugging happens.
- The path to M1 deliberately skips multicore. Executors are single core until phase 7.
- Phase 6b came before everything else: later phases build on the M1-path
  libraries, so those are finished first instead of carried forward as subsets.
- Phase 6c comes before phase 7 for the same reason, and for a second one: phase 7
  reorganizes and releases the M1-path libraries, and a release should not carry a known
  TCP stall or untested compliance claims. Within 6c the order is its section order:
  bugs, failure paths, hazards, platform, performance, evidence, documents.
- After M1c, phases 7 to 13 can be reordered by interest, except that phase 7's library
  areas and HAL come first: they move every library, and the standalone releases fix the
  names. Phase 13 needs phase 7's SNTP and HAL.
- Phase 15 (physical hardware) is last, after the cloud hosts of phase 14.
- From 6c on, a phase is declared done by the owner, after the `adversarial-review` skill
  has been run over it in a fresh session ([plan/rules.md](plan/rules.md)).

## Milestones

| Milestone | Reached when | Phase |
|---|---|---|
| **M1: One web application, no OS and Linux** | See [M1 definition](plan/milestones.md#m1-definition). | 6 |
| **M1b: M1, complete** (declared; superseded by M1c) | The M1 application and every library on its path meet the release criteria for their M1 scope: requirement-level standards compliance, fuzzed and benchmarked, a simulated composition, interoperability tested, entropy-seeded (the 24-hour soak is deferred indefinitely). See [M1b definition](plan/milestones.md#m1b-definition). | 6b |
| **M1c: M1, hardened** (declared 2026-12-08) | The same scope with "implemented" meaning complete and robust: no known bug, every resource failure handled and tested, no hazard left by a deferral, a platform that fails loudly, every compliance claim backed by a test that exists, and an adversarial review with nothing open. Declared by Claude at the owner's direction. See [M1c definition](plan/milestones.md#m1c-definition). | 6c |
| **M2: Scale and standalone releases** (declared 2026-12-09; see [M2 definition](plan/milestones.md#m2-definition)) | Executors run one per core with bounded cross-core messaging; the HTTP/1.1 client exists, with prepared headers and buffered requests and responses; an SNTP client and server exist; the M1-path libraries are released standalone with published benchmarks against tuned alternatives. | 7 |
| M3: Portable and constrained | The M1 application runs on a second architecture under QEMU, and a no-heap, no-OS coroutine application with bounded frame storage runs on an emulated microcontroller. | 8 |
| M4: HTTPS | The M1 application serves TLS 1.3 with the project's own TLS stack, and a plaintext build contains no TLS code. | 10 |
| M5: Real machines | Hyper-V, a cloud VM, x86-64 bare metal and the Raspberry Pi boards run the application with native networking and out-of-band diagnostics. Open-ended; reached item by item. | 14, 15 |
