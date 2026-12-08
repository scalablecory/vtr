# Plan

This is the working roadmap for vtr. It is derived from the draft architecture proposal
(December 2026), which is itself not final: phase order, library names and scope are expected
to change as research and prototypes come in. Update it when they do.

This file is the index: status, ordering and milestones. The detail lives in [plan/](plan/):

- [plan/milestones.md](plan/milestones.md): the M1 and M1b definitions and acceptance tests.
- [plan/rules.md](plan/rules.md): rules every phase must meet before it is marked done.
- `plan/phase-NN-*.md`: one file per phase, with its work items (checkboxes), decisions to
  close and exit criteria; linked from the status table.
- [plan/decisions-and-risks.md](plan/decisions-and-risks.md): open decisions and known risks.

When work lands, tick its checkbox in the phase file, update the phase's row below if its
status changed, and update the date here, all in the same commit.

Last updated: 2026-12-07 (phase 6b: network completeness, virtio offloads and link state, HTTP streaming, retention, trailers, Date, SIMD parser; simulated M1 composition; fuzz targets and campaign; interoperability, netem and exhaustion tests; counters and /stats; idle and FIN-WAIT-2 fixes from the soak; release check over every library with examples, benchmarks and footprint gates; compliance matrices for every register specification, with the gaps they found fixed; coverage report, CI lint and nightly jobs, performance targets met; TCP send and receive without the ring copy; M1-path libraries raised to preview 0.2.0; plan: library areas and compile-time HAL, write options, HTTP prepared headers and buffering, SNTP in phase 7, precision time as phase 15)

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
| [6b](plan/phase-06b-m1-completion-m1b.md) | M1 completion: release criteria, review findings, performance (**M1b**) | Host, QEMU | In progress |
| [7](plan/phase-07-multicore-m2.md) | Library areas and compile-time HAL, multicore executor, write options, HTTP client with prepared headers and buffering, SNTP, standalone library releases (**M2**) | Host | Not started |
| [8](plan/phase-08-second-arch-m3.md) | Second architecture and a constrained no-heap profile, on QEMU (**M3**) | QEMU | Not started |
| [9](plan/phase-09-protocol-completeness.md) | Protocol completeness: IPv6, full TCP feature set, DNS | Host, QEMU | Not started |
| [10](plan/phase-10-tls-m4.md) | Crypto, X.509, TLS (**M4**) | Host, QEMU | Not started |
| [11](plan/phase-11-http2-http3.md) | HTTP/2, QUIC, HTTP/3, connection pooling | Host, QEMU | Not started |
| [12](plan/phase-12-storage-operability.md) | Storage, filesystems, operability, hardening | Host, QEMU | Not started |
| [13](plan/phase-13-clouds.md) | Hyper-V, AWS, Azure | External hosts | Not started |
| [14](plan/phase-14-hardware.md) | Physical hardware: RP2350, Raspberry Pi, ESP32, x86-64 bare metal, NICs | Hardware | Not started |
| [15](plan/phase-15-precision-time.md) | Precision time: NTP interleaved mode and NTPv5, PPS, GNSS, oscillator disciplining and statistics | Host, QEMU (hardware parts in 14) | Not started |

## No blocking on hardware

Phases 0 to 12, phase 15 apart from its hardware verification, and milestones M1 to M4
need nothing but a development machine and QEMU.
Every exit criterion in those phases is checked by a test that runs in CI on emulated or
simulated devices.

Phases 13 and 14 depend on things that may not be available (a Hyper-V host, cloud accounts,
boards, NICs). They are a pool of independent items, picked up whenever the hardware is at
hand, and nothing in an earlier phase may wait on them. When a design question can only be
settled on real hardware (non-coherent DMA, real interrupt timing), the earlier phase records
the assumption and moves on; phase 14 verifies it.

## Ordering

Phases are not strictly sequential:

- Phase 3 (native boot) is independent of phases 4 and 5 (portable protocols, developed and
  tested on the host). They run in parallel and converge in phase 6.
- Linux with io_uring is a first-class target from phase 2, not a later port. Every I/O
  abstraction on the M1 path has a Linux implementation, a no-OS implementation and a
  simulated one before M1 is declared (see [plan/rules.md](plan/rules.md)), and Linux is
  where most development and debugging happens.
- The path to M1 deliberately skips multicore. Executors are single core until phase 7.
- Phase 6b comes next and before everything else: later phases build on the M1-path
  libraries, so those are finished first instead of carried forward as subsets.
- After M1b, phases 7 to 12 can be reordered by interest, except that phase 7's library
  areas and HAL come first: they move every library, and the standalone releases fix the
  names. Phase 15 needs phase 7's SNTP and HAL; its hardware parts are verified in 14.

## Milestones

| Milestone | Reached when | Phase |
|---|---|---|
| **M1: One web application, no OS and Linux** | See [M1 definition](plan/milestones.md#m1-definition). | 6 |
| **M1b: M1, complete** | The M1 application and every library on its path meet the release criteria for their M1 scope: requirement-level standards compliance, fuzzed and benchmarked, a simulated composition, interoperability and soak tested, entropy-seeded. See [M1b definition](plan/milestones.md#m1b-definition). | 6b |
| M2: Scale and standalone releases | Executors run one per core with bounded cross-core messaging; the HTTP/1.1 client exists, with prepared headers and buffered requests and responses; an SNTP client and server exist; the M1-path libraries are released standalone with published benchmarks against tuned alternatives. | 7 |
| M3: Portable and constrained | The M1 application runs on a second architecture under QEMU, and a no-heap, no-OS coroutine application with bounded frame storage runs on an emulated microcontroller. | 8 |
| M4: HTTPS | The M1 application serves TLS 1.3 with the project's own TLS stack, and a plaintext build contains no TLS code. | 10 |
| M5: Real machines | Hyper-V, a cloud VM, x86-64 bare metal and the Raspberry Pi boards run the application with native networking and out-of-band diagnostics. Open-ended; reached item by item. | 13, 14 |
