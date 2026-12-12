# Plan

This is the working roadmap for vtr. It is derived from the draft architecture proposal
(December 2026), which is itself not final: phase order, library names and scope are expected
to change as research and prototypes come in. Update it when they do.

This file is the index: status, ordering and milestones. The detail lives in [plan/](plan/):

- `plan/phase-NN-*.md`: one file per open phase, with its work items (checkboxes),
  decisions to close and exit criteria; linked from the status table.
- [plan/done/](plan/done/): the finished phases' files, unchanged, as their record.
- [plan/history.md](plan/history.md): what landed, newest first.
- [plan/milestones.md](plan/milestones.md): the milestone definitions and acceptance tests.
- [plan/rules.md](plan/rules.md): rules every phase must meet before it is marked done.
- [plan/decisions-and-risks.md](plan/decisions-and-risks.md): open decisions and known risks.
- [plan/reviews/](plan/reviews/): review reports, whose findings the phases cite by id.
- [plan/adhoc/](plan/adhoc/README.md): work outside the roadmap, one document per branch.

When work lands, tick its checkbox in the phase file, update the phase's row below if its
status changed (one short sentence; the detail goes in a line of `plan/history.md`), and
update the date here, all in the same commit. When a phase is done, its file moves to
`plan/done/`.

Last updated: 2026-12-11 (phase 9 started on the owner's goal "execute the plan through
M5"; phase 11's HTTP/2 library landed and phase 13b started beside it; phase 12's
storage items started: block devices, virtio-blk, partitions and FAT; phase 13 started
with the full NTP client; the gap review's findings placed in phases 10 to 14, with new
phases 11b and 13c; see `plan/history.md`).

## Status

| Phase | Deliverable | Needs | Status |
|---|---|---|---|
| [0](plan/done/phase-00-foundations.md) | Foundations: decisions, process, build and QEMU test scaffolding | Host | Done |
| [1](plan/done/phase-01-core-primitives.md) | Buffers, allocation interfaces, I/O contracts, time, simulation | Host | Done |
| [2](plan/done/phase-02-executor-io-uring.md) | Cooperative executor, async synchronization and io_uring backend, single core | Host | Done |
| [3](plan/done/phase-03-native-boot.md) | Native boot on QEMU | QEMU | Done |
| [4](plan/done/phase-04-ipv4.md) | IPv4 network cores: Ethernet, ARP, IPv4, UDP, TCP, DHCPv4, mDNS | Host | Done |
| [5](plan/done/phase-05-http1.md) | HTTP/1.1 | Host | Done |
| [6](plan/done/phase-06-virtio-web-app-m1.md) | VirtIO-net and the web application on QEMU and on Linux (**M1**) | Host, QEMU | Done |
| [6b](plan/done/phase-06b-m1-completion-m1b.md) | M1 completion: release criteria, review findings, performance (**M1b**) | Host, QEMU | Done as declared; the 24-hour soak deferred indefinitely by the owner |
| [6c](plan/done/phase-06c-m1-hardening-m1c.md) | M1 hardening: bugs, failure paths, half-built mechanisms, platform robustness, evidence for every compliance claim (**M1c**) | Host, QEMU | Done; M1c declared 2026-12-08 |
| [7](plan/done/phase-07-multicore-m2.md) | Library areas and compile-time HAL, multicore executor, write options, HTTP client with prepared headers and buffering, SNTP, standalone library releases (**M2**) | Host | Done; M2 declared 2026-12-09; open findings carried to phase 8 |
| [8](plan/done/phase-08-second-arch-m3.md) | Second architecture and a constrained no-heap profile, on QEMU (**M3**) | QEMU | Done; M3 declared 2026-12-09; open review findings carried to phase 9 |
| [9](plan/phase-09-protocol-completeness.md) | Protocol completeness: IPv6, full TCP feature set, DNS | Host, QEMU | In progress (started 2026-12-10, owner's goal: through M5); M3 findings and branch leftovers done, TCP feature set in (timestamps, SACK, ECN, RACK-TLP, CUBIC, pacing), SYN cookies, UDP by peer, IPv4 output fragmentation, DHCP options 26 and 121 and long options; IPv6 (decision 0043) with DHCPv6, its five RFC matrices without open rows, SYN cookies and the indexed lookup over IPv6; a DNS stub resolver (NTP by name); mDNS over IPv6 and DNS-SD (decision 0044), the web app browsable as `_http._tcp`; virtio-net with ECAM, mergeable and indirect buffers and TCP segmentation offload; per-core stacks with flow steering over multiqueue virtio (`multiqueue-http`); the Linux differential over IPv4 and IPv6 with the extended TCP features (D-SACK added) |
| [10](plan/phase-10-tls-m4.md) | Crypto, X.509, TLS (**M4**) | Host, QEMU | Not started |
| [11](plan/phase-11-http2-http3.md) | HTTP/2, QUIC, HTTP/3, connection pooling | Host, QEMU | In progress: `http2` (h2c, HPACK, RFC 9218 priorities; h2spec 146/146), TLS ALPN and review open |
| [11b](plan/phase-11b-io-model.md) | One I/O model over more backends: buffer rings and multishot in io_uring, IPv6 hosted sockets, epoll, Windows IOCP, Registered I/O and I/O rings, judged first on a prototype (decisions 0053 and 0054) | Host (Windows VM for its Windows items) | Not started (added 2026-12-11 from the gap review) |
| [12](plan/phase-12-storage-operability.md) | Storage, filesystems, operability, hardening | Host, QEMU | In progress (started 2026-12-11): block devices (decision 0051, proposed) on memory, io_uring and virtio-blk, MBR and GPT, FAT12/16/32 with power-loss sweeps; nvme, exfat and the review open |
| [13](plan/phase-13-precision-time.md) | Precision time: a multi-source NTP client that converges like chrony or better, NTP interleaved mode and NTPv5, PPS, GNSS, oscillator disciplining and statistics | Host, QEMU (hardware parts in 15) | In progress: full NTP client, interleaved mode, oscillator statistics and selection, and the carried items landed (decisions 0055 to 0058) |
| [13b](plan/phase-13b-emulated-devices.md) | Devices and boards on emulation: Raspberry Pi silicon on QEMU `raspi3b`, GEM and GIC-400 on `xlnx-zcu102`, PCIe, USB, SD, Intel NICs, register models for the rest (**M5**) | Host, QEMU | Started: the kernel-image platform boots raspi3b, raspi4b, virt and xlnx-zcu102; BCM2835 drivers and the Cadence UART landed |
| [13c](plan/phase-13c-radio.md) | Radio networks on simulation: a packet-radio contract and simulated medium, MeshCore over LoRa, a Bluetooth LE host stack, Thread (not part of M5) | Host, QEMU | Not started (added 2026-12-11 from the gap review) |
| [14](plan/phase-14-clouds.md) | Hyper-V, AWS, Azure | External hosts | Not started |
| [15](plan/phase-15-hardware.md) | Physical hardware, the final bring-up once everything else is complete: what emulation stood in for verified on boards, and the drivers with neither emulation nor public registers | Hardware | Not started |

## No blocking on hardware

Phases 0 to 13c and milestones M1 to M5 need nothing but a development machine and QEMU
(phase 13's hardware verification is an item of phase 15; phase 11b's Windows items
also need a Windows VM, which the owner provides).
Every exit criterion in those phases is checked by a test that runs in CI on emulated or
simulated devices.

Final hardware bring-up waits until everything else is complete, and as much as possible
is stood up on QEMU first (the owner's direction, 2026-12-09). Phase 13b therefore runs
every driver that has a QEMU device model, and gives every other block with a public
register specification a simulated register model. Phase 15 is left with two kinds of
work: verifying on boards what emulation stood in for, and the few drivers that have
neither emulation nor public registers.

Phases 14 and 15 depend on things that may not be available (a Hyper-V host, cloud
accounts, boards). Nothing in an earlier phase may wait on them. When a design question
can only be settled on real hardware (non-coherent DMA, real interrupt timing), the
earlier phase records the assumption and moves on; phase 15 verifies it.

## Ordering

Phases are not strictly sequential:

- Linux with io_uring is a first-class target, not a later port. Every I/O abstraction has
  a Linux implementation, a no-OS implementation and a simulated one (see
  [plan/rules.md](plan/rules.md)), and Linux is where most development and debugging
  happens.
- Phases 9 to 13c can be reordered by interest. The exceptions:
  - 13b needs phase 8's AArch64 and driver foundations, and phase 12's `block` and
    `nvme`.
  - 11b's prototype needs phase 10's TLS record code. Its Windows items need the owner's
    VM.
  - 13c is not part of M5. Its Thread item needs phase 14's multiple-interface item.

  Each phase starts with the items carried into it (open review findings, open items of
  merged ad-hoc branches).
- Phase 15 (physical hardware) is last, after everything else, including the cloud hosts
  of phase 14.
- From 6c on, a phase is declared done by the owner, after the `adversarial-review` skill
  has been run over it in a fresh session ([plan/rules.md](plan/rules.md)).

How the finished phases were ordered (phase 3 beside 4 and 5, 6b and 6c before 7) is in
[plan/history.md](plan/history.md#ordering-of-the-finished-phases).

## Milestones

| Milestone | Reached when | Phase |
|---|---|---|
| **M1: One web application, no OS and Linux** | See [M1 definition](plan/milestones.md#m1-definition). | 6 |
| **M1b: M1, complete** (declared; superseded by M1c) | The M1 application and every library on its path meet the release criteria for their M1 scope: requirement-level standards compliance, fuzzed and benchmarked, a simulated composition, interoperability tested, entropy-seeded (the 24-hour soak is deferred indefinitely). See [M1b definition](plan/milestones.md#m1b-definition). | 6b |
| **M1c: M1, hardened** (declared 2026-12-08) | The same scope with "implemented" meaning complete and robust: no known bug, every resource failure handled and tested, no hazard left by a deferral, a platform that fails loudly, every compliance claim backed by a test that exists, and an adversarial review with nothing open. Declared by Claude at the owner's direction. See [M1c definition](plan/milestones.md#m1c-definition). | 6c |
| **M2: Scale and standalone releases** (declared 2026-12-09) | Executors run one per core with bounded cross-core messaging; the HTTP/1.1 client exists, with prepared headers and buffered requests and responses; an SNTP client and server exist; the M1-path libraries are released standalone with published benchmarks against tuned alternatives. See [M2 definition](plan/milestones.md#m2-definition). | 7 |
| M3: Portable and constrained | The M1 application runs on a second architecture under QEMU, and a no-heap, no-OS coroutine application with bounded frame storage runs on an emulated microcontroller. | 8 |
| M4: HTTPS | The M1 application serves HTTPS (TLS 1.3, the project's own stack) and plain HTTP at the same time, and a plaintext-only build contains no TLS code. | 10 |
| M5: Boards on emulation | The M1 application runs in CI on QEMU `raspi3b` (as the Pi 3B and Zero 2 W compositions), on `xlnx-zcu102` over GIC-400 and Cadence GEM, and on `q35` over `e1000e` and `igb`. Every Raspberry Pi driver that QEMU does not model passes its contract suite against a register model, and what is left for phase 15 needs a board. | 13b |
| M6: Real machines | Hyper-V, a cloud VM, x86-64 bare metal and the Raspberry Pi boards run the application with native networking and out-of-band diagnostics. Open-ended; reached item by item. | 14, 15 |
