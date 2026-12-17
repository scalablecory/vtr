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
- [plan/reviews/](plan/reviews/README.md): review reports, whose findings the phases cite
  by id; the index counts each report's open findings.
- [plan/adhoc/](plan/adhoc/README.md): work outside the roadmap, one document per branch.
- [plan/upkeep.md](plan/upkeep.md): standing work on the repository itself, outside the
  phases.

When work lands, tick its checkbox in the phase file, update the phase's row below if its
status changed (one short sentence; the detail goes in a line of `plan/history.md`), and
update the date here, all in the same commit. When a phase is done, its file moves to
`plan/done/`.

Last updated: 2026-12-16. What changed is in [plan/history.md](plan/history.md).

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
| [6b](plan/done/phase-06b-m1-completion-m1b.md) | M1 completion: release criteria, review findings, performance (**M1b**) | Host, QEMU | Done as declared; the 24-hour soak deferred indefinitely |
| [6c](plan/done/phase-06c-m1-hardening-m1c.md) | M1 hardening: bugs, failure paths, half-built mechanisms, platform robustness, evidence for every compliance claim (**M1c**) | Host, QEMU | Done; M1c declared 2026-12-08 |
| [7](plan/done/phase-07-multicore-m2.md) | Library areas and compile-time HAL, multicore executor, write options, HTTP client with prepared headers and buffering, SNTP, standalone library releases (**M2**) | Host | Done; M2 declared 2026-12-09 |
| [8](plan/done/phase-08-second-arch-m3.md) | Second architecture and a constrained no-heap profile, on QEMU (**M3**) | QEMU | Done; M3 declared 2026-12-09 |
| [9](plan/done/phase-09-protocol-completeness.md) | Protocol completeness: IPv6, full TCP feature set, DNS | Host, QEMU | Done (closed 2026-12-13); what its review left is in phase 10 |
| [10](plan/done/phase-10-tls-m4.md) | Crypto, X.509, TLS (**M4**) | Host, QEMU | Done (closed 2026-12-14, the owner); M4 declared 2026-12-13. Its leftovers moved to 12b, 12c, 13g, 13k and 15 |
| [11](plan/phase-11-http2-http3.md) | HTTP/2, QUIC, HTTP/3, connection pooling | Host, QEMU | In progress: `http2` and `quic` landed (the QUIC review's findings fixed); HTTP/2 over TLS (ALPN h2) and QUIC over the TLS library (interop with aioquic) landed and reviewed (findings fixed, one partial); HTTP/3 and the pool are open and wait for 11b's verdict |
| [11b](plan/phase-11b-io-model.md) | One I/O model: the stream contract judged on a prototype (decisions 0053 and 0054), then buffer rings and multishot in io_uring and IPv6 hosted sockets | Host | Not started (added 2026-12-11); its prototype comes before phase 11's HTTP/3 |
| [11c](plan/phase-11c-io-backends.md) | More I/O backends: epoll, Windows IOCP, Registered I/O and I/O rings | Host, Windows VM | Not started (split from 11b, 2026-12-13) |
| [12](plan/done/phase-12-storage.md) | Storage: block devices, NVMe, partitions, FAT, exFAT, raw flash | Host, QEMU | Done (closed 2026-12-14, the owner): block devices, nvme, partitions, FAT and exFAT landed and reviewed; raw flash moved to 13f, the rest to 12b, 13g and 13k |
| [12b](plan/phase-12b-operability.md) | Operability, hardening and security: diagnostics, telemetry, signed images and update, configuration, overload defence, soak; post-quantum key exchange and phase 10's carried security items | Host, QEMU | Not started (split from 12, 2026-12-13) |
| [12c](plan/phase-12c-local-network.md) | The local link and interfaces: mDNS querier, IPv4 link-local, IGMPv3, the multiple-interface decision, AF_XDP, a DHCPv4 server, external test evidence for the network libraries | Host | In progress (split from 12, 2026-12-13): IGMPv3 and IPv4 link-local landed 2026-12-16 (`linklocal`, the hosts' fallback, `hello_web_link_local_qemu`) |
| [12d](plan/phase-12d-application-libraries.md) | Application libraries: `compress`, `json`, `web` | Host | In progress (split from 12, 2026-12-13): `uri`, the routing core, coroutine handlers, the host compositions with `vtr_app` and the run command landed and reviewed |
| [12e](plan/phase-12e-transactional-store.md) | A transactional store: files, ordered collections and embedding collections in one optimistic transaction | Host, QEMU | Not started (added 2026-12-13; the design is decided in [design/txstore.md](design/txstore.md), the decision record is its first item) |
| [12f](plan/phase-12f-proxies.md) | Proxies: one connection factory concept for direct, SOCKS5 and HTTP CONNECT connects (each a stream), proxy servers, and the `http` client on the factory | Host, QEMU | Started (added 2026-12-14, the owner): decision 0106 drafted and the owner's answers recorded |
| [12g](plan/phase-12g-showcase.md) | The hello-web showcase: one example with every HTTP version, NTP time, JSON in and out, IPv6 and mDNS, a self-signed certificate, the event log on the console and display, and the error page with async frames (M5; first in the order) | Host, QEMU | In progress: the font, the `log` library, the text grid and the UEFI display (x86-64, AArch64) landed; next the display sink, NTP pools and the `/ntp` page (added 2026-12-14, the owner) |
| [13](plan/phase-13-precision-time.md) | Precision time: a multi-source NTP client that converges like chrony or better, NTP interleaved mode and NTPv5, PPS, GNSS, oscillator disciplining and statistics | Host, QEMU (hardware parts in 15) | In progress: the full NTP client and oscillator statistics landed |
| [13b](plan/done/phase-13b-emulated-devices.md) | Boards on emulation: the boot path, the devices the compositions use (USB, SD, GEM, Intel NICs) and the M1 app on QEMU `raspi3b`, `xlnx-zcu102` and `q35` (**M5**, with 13f) | Host, QEMU | Items complete (2026-12-13): the M1 app on raspi3b (Pi 3B, Zero 2 W, the 3B's LAN9514 build), xlnx-zcu102's GEM and q35's e1000e and igb, each with its twin and footprint gate; gaps moved to 13f and 15. Done (closed 2026-12-14, the owner: its last-line and review conditions are M5's own) |
| [13h](plan/phase-13h-workability.md) | Agent workability: the agent-workability review's findings (AW-1 to AW-44) as work, in waves that fan out across agents: true documents, the instructions restructured, checks and ratchets, structural code work, measuring (part of M5, like every phase but 14 and 15; its correctness questions first) | Host | In progress (added 2026-12-13, the owner): waves A to C, the header splits (storage, drivers, network protocols), five tool batches and `tools/plan.py` landed; its standing tool requests and splits moved to `plan/tools.md` and `plan/upkeep.md` (2026-12-14) |
| [13f](plan/phase-13f-peripheral-drivers.md) | The drivers no composition needs, on QEMU and register models: the BCM2837 peripherals, serial-bus concepts, PCIe enumeration, xHCI, SDIO, SPI NOR, RP1, RP2350 blocks (**M5**, with 13b) | Host, QEMU | Started: the GPIO, SPI, I²C, I²S and PWM concepts (simulated); partial (no review yet): PCIe enumeration on virt, xHCI on qemu-xhci, and the BCM2837's GPIO, clocks, thermal, revision, framebuffer, BSC I²C, SPI0, AUX SPI and DMA on raspi3b (PCM/I²S, PWM and GPCLK open) |
| [13g](plan/phase-13g-virtual-machines.md) | Virtual-machine targets on QEMU, ahead of phases 14 and 15: GICv3 and ACPI on Arm, virtio-console, microvm; Hyper-V (enlightenments, VMBus, NetVSC, StorVSC) and the clouds' code (ENA, MANA, images, metadata clients, `uring` NIC features) on QEMU/KVM, models and simulated services | Host, QEMU | Started (split from 13b, 2026-12-13): one item landed |
| [13i](plan/phase-13i-general-heap.md) | A general-purpose heap, available to no-OS code where a heap fits (pools and arenas stay preferred where performance calls for them): per-core heaps, huge pages where the CPU has them, a hardened default, a `pmr` resource, a Linux `malloc` shim for testing, a coalescing native page allocator (M5) | Host, QEMU | Not started (added 2026-12-13, the owner) |
| [13j](plan/phase-13j-exceptions.md) | vtr designed around C++ exceptions, with RTTI, in every build: an in-tree no-OS unwinder and runtime with type info and `dynamic_cast`, propagation through coroutines, values kept for non-failures and line-rate input, every library converted by layer (M5; first after 13b and 13f) | Host, QEMU | In progress (added 2026-12-13, the owner): the decision, the in-tree runtime and unwinder, coroutine propagation, the error kinds, E1 to E7 and E8's packet devices landed; E8's clock and memory providers, the throw traces' T1 to T10 (decision 0107) and E9 open |
| [13k](plan/phase-13k-hardware-ready.md) | Hardware-ready: every driver, composition and test phase 15 needs that needs no hardware, written against QEMU or models built from the best references, with each model's uncertain points listed for the board (M5) | Host, QEMU | Not started (added 2026-12-13, the owner's definition of M6) |
| [13c](plan/phase-13c-radio.md) | Radio networks on simulation: a packet-radio contract and simulated medium, MeshCore over LoRa, a Bluetooth LE host stack, Thread, Matter, Zigbee | Host, QEMU | Not started (added 2026-12-11; Matter and Zigbee added 2026-12-13) |
| [13d](plan/phase-13d-audio.md) | Contour audio to a measured product: bass-preset and alias measurements, quiet CPU baselines, the general streaming contracts, listening-selected sound targets | Host | Started: eleven experimental `media` audio components and the `contour-wav` application landed from the ad-hoc branch (2026-12-12); its open items carried (counts in "What's left") |
| [13e](plan/phase-13e-gpsdo-hat.md) | The GPSDO HAT for the Raspberry Pi: BOM, schematic and routed board ready to order, the RP2350 firmware as a vtr image with its twin, the update paths | Host, QEMU | Started: the HAT's libraries, drivers, firmware composition and twin, and its schematic and placement, landed from the ad-hoc branch (2026-12-12, incomplete); routing, reviews and the other open items left (counts in "What's left") |
| [14](plan/phase-14-clouds.md) | Clouds, bring-up only: 13g's code run and verified on AWS and Azure instances, and the measurements that need a cloud host's NIC (**M7**, after M5) | Cloud accounts | Not started |
| [15](plan/phase-15-hardware.md) | Hardware bring-up only: subsystems turned on one by one with each board's bring-up image, contract suites and each README's "To verify on hardware" list, on Hyper-V, x86-64, the microcontrollers and the Raspberry Pi boards; no new drivers (**M6**, after M5) | Hardware | Not started |

## What's left

Generated from the phase files' checkboxes by `tools/plan.py write`; `tools/ci.sh deps`
fails when it is stale. The status sentences above are written by hand; a "Not started"
row over ticked items is marked here.

<!-- generated by tools/plan.py: do not edit by hand -->
21 phase files open: 327 open, 433 open sub-items, 553 ticked. Each lists its first 3 open items (a ticked one has open gaps); `tools/plan.py left [PHASE...] [--depth 2]` lists them all.

- [11](plan/phase-11-http2-http3.md): 12 open, 18 open sub-items, 37 ticked (the first 3 of 13 below)
  - HTTP/2 with HPACK, flow control, stream limits and prioritization. (3 open sub-items)
  - Prepared header sets for HTTP/2 and HTTP/3 (phase 7 concept): (1 open sub-item)
  - quic: transport, streams, recovery, congestion control, migration. (6 open sub-items)
- [11b](plan/phase-11b-io-model.md): 10 open, 2 open sub-items, 1 ticked (the first 3 of 11 below); the status row says "Not started"
  - The stream concept, io::reader, io::send_ring, and adapters to and from...
  - A parse library (kernel helpers, the seam iterator, check_splits) with the...
  - uring::tcp_stream on the contract with a buffer ring, then the http server...
- [11c](plan/phase-11c-io-backends.md): 3 open, 0 open sub-items, 0 ticked
  - A Linux epoll backend, passing the same contract suites, with a benchmark...
  - The Windows toolchain:
  - Registered I/O (GAP-33), then Windows I/O rings (GAP-34), starting with the...
- [12b](plan/phase-12b-operability.md): 10 open, 9 open sub-items, 0 ticked (the first 3 of 10 below)
  - Production operability: (9 open sub-items)
  - telemetry histograms and tracing (architecture sections 5 and 12; GAP-7).
  - Slow-sender and connection-exhaustion defence (scheduled by the owner...
- [12c](plan/phase-12c-local-network.md): 7 open, 23 open sub-items, 8 ticked (the first 3 of 7 below)
  - Zero configuration on the local link (GAP-11, GAP-12, GAP-14). (8 open sub-items)
  - More than one interface (GAP-13): (1 open sub-item)
  - AF_XDP as a packet device in hal/linux (GAP-7).
- [12d](plan/phase-12d-application-libraries.md): 4 open, 55 open sub-items, 90 ticked (the first 3 of 6 below)
  - compress: inflate first (a client must accept what servers send), deflate...
  - (ticked) json: a streaming reader and writer that don't allocate (RFC 8259), useful... (1 open sub-item)
  - charconv (the owner, 2026-12-15): (8 open sub-items)
- [12e](plan/phase-12e-transactional-store.md): 17 open, 3 open sub-items, 0 ticked (the first 3 of 17 below)
  - 1. Decision record (the next free number; - Governs: the new directories):
  - 2. reduce: the concept, the scalar reference with its fixed summation order...
  - 3. txstore skeleton (the new-library layout) with the format:
- [12f](plan/phase-12f-proxies.md): 11 open, 0 open sub-items, 1 ticked (the first 3 of 11 below)
  - The direct factories on the concept:
  - SOCKS5 client as a factory over an inner factory (RFC 1928; username and...
  - SOCKS4 and SOCKS4a clients and servers (the owner, 2026-12-14; decision 0106...
- [12g](plan/phase-12g-showcase.md): 6 open, 110 open sub-items, 223 ticked (the first 3 of 9 below)
  - hello-web, the full demo (the owner, 2026-12-14): (58 open sub-items)
  - (b) async frames in the page (decision 0107 items 1 to 3; 13j's T1 and T2): (6 open sub-items)
  - (ticked) (c) names in an image (decision 0107 item 10; 13j's T9): (2 open sub-items)
- [13](plan/phase-13-precision-time.md): 11 open, 9 open sub-items, 20 ticked (the first 3 of 13 below)
  - (ticked) A full NTP client: (2 open sub-items)
  - The review of phase 13 (plan/reviews/2026-12-11-p13-time.md, 2026-12-11; 15...
  - Interleaved mode ("xleave", draft-ietf-ntp-interleaved-modes): (1 open sub-item)
- [13h](plan/phase-13h-workability.md): 30 open, 68 open sub-items, 65 ticked (the first 3 of 41 below)
  - (ticked) D21: re-point the sixteen rfc9293.md rows that cite next_output. (1 open sub-item)
  - (ticked) C14: the decision template's "Governs:" line, backfilled by script; numbered... (3 open sub-items)
  - (ticked) C1 and C2: sort every rule into enforced, ratcheted or advice; cut CLAUDE.md... (2 open sub-items)
- [13f](plan/phase-13f-peripheral-drivers.md): 32 open, 39 open sub-items, 19 ticked (the first 3 of 37 below)
  - SDHOST, the BCM2835's other SD controller (the card is on the Arasan SDHCI...
  - SDMA and ADMA2 in hal/sdhci (PIO only today).
  - SD speed modes above default speed (CMD6 switch, high speed; UHS where a...
- [13g](plan/phase-13g-virtual-machines.md): 20 open, 3 open sub-items, 1 ticked (the first 3 of 20 below)
  - Open items of decision 0036, carried from phase 8 (the Arm cloud hosts of...
  - virtio-console:
  - MicroVM targets on QEMU's microvm machine: (1 open sub-item)
- [13i](plan/phase-13i-general-heap.md): 16 open, 0 open sub-items, 0 ticked (the first 3 of 16 below)
  - Decision record:
  - No-OS wiring:
  - Memory-provider contract:
- [13j](plan/phase-13j-exceptions.md): 9 open, 73 open sub-items, 69 ticked (the first 3 of 14 below)
  - (ticked) E3. The DWARF unwinder (CFI parser and row interpreter, .eh_frame_hdr... (2 open sub-items)
  - (ticked) E4. The personality routine, LSDA parser, __cxa_* layer, per-core pool and... (3 open sub-items)
  - At E9's start, research/exceptions-api-conventions/survey.py moves to a new...
- [13k](plan/phase-13k-hardware-ready.md): 23 open, 7 open sub-items, 16 ticked (the first 3 of 26 below); the status row says "Not started"
  - 1. Decision record:
  - 2. A bring-up image per board, built from the 13b validation image.
  - 3. The real-hardware tests written and passing where they can run:
- [13c](plan/phase-13c-radio.md): 8 open, 8 open sub-items, 0 ticked (the first 3 of 8 below)
  - A decision record for the new library area (radio, or another name), as...
  - Foundations (GAP-21): (4 open sub-items)
  - MeshCore (GAP-25):
- [13d](plan/phase-13d-audio.md): 31 open, 1 open sub-items, 1 ticked (the first 3 of 31 below)
  - Compare the supplied bass preset (120 Hz band, 20 ms detection, 5 ms relief...
  - Prepare the comparative listening of the feedforward dynamic band and onset...
  - Bass dynamics (decision 0085) to implemented:
- [13e](plan/phase-13e-gpsdo-hat.md): 32 open, 2 open sub-items, 2 ticked (the first 3 of 33 below)
  - Merge ghat-outputs (L6; last commit b95a21ac; worktree...
  - No HAT component has had its fresh-session adversarial review.
  - (ticked) Benchmarks on a quiet machine: (2 open sub-items)
- [14](plan/phase-14-clouds.md): 6 open, 0 open sub-items, 0 ticked (the first 3 of 6 below)
  - AWS: the image (13g) boots on an instance with ENA and NVMe, x86-64 and...
  - Azure: the image (13g) boots with VMBus, NetVSC and MANA (accelerated...
  - Verify the multiple-interface support (phase 12c) on an instance with two NICs.
- [15](plan/phase-15-hardware.md): 29 open, 3 open sub-items, 0 ticked (the first 3 of 29 below)
  - The bring-up image on every board and revision, to its last step.
  - The compositions and contract suites on the board, and the DMA...
  - Verify what emulation could not show (moved from 13b on 2026-12-13):
<!-- end generated -->

## No blocking on hardware

Phases 0 to 13k and milestones M1 to M5 need nothing but a development machine and QEMU
(phase 13's hardware verification is an item of phase 15; phase 11c's Windows items
also need a Windows VM, which the owner provides).
Every exit criterion in those phases is checked by a test that runs in CI on emulated or
simulated devices.

Final hardware bring-up waits until everything else is complete, and as much as possible
is stood up on QEMU first (the owner's direction, 2026-12-09). Phase 13f (after 13b)
therefore runs every driver that has a QEMU device model, and gives every other block
with a public register specification a simulated register model; 13k writes the parts
known only from references, the board compositions and the bring-up images (the 13f,
13k and 15 boundary in `plan/rules.md`). Phase 15 is left with verifying on boards what
emulation and the models stood in for.

Phases 14 and 15 depend on things that may not be available (a Hyper-V host, cloud
accounts, boards). Nothing in an earlier phase may wait on them. When a design question
can only be settled on real hardware (non-coherent DMA, real interrupt timing), the
earlier phase records the assumption and moves on; phase 15 verifies it.

## Ordering

The milestones' order (the owner, 2026-12-17) replaces what follows where they
disagree: M5 the hello-web showcase, M6 its performance, M7 encrypted DNS, M8 the
Raspberry Pi drivers on QEMU, M9 Hyper-V and Windows, M10 to M17 one per hardware
target, M18 the rest of the libraries, M19 the cloud images
([plan/milestones.md](plan/milestones.md#the-milestones-after-m4-the-owner-2026-12-17)).
The lanes below still say how the showcase is built.

The owner's priority (2026-12-14): first the hello-web showcase (12g), complete; then
everything else before hardware, M5's criteria first; then hardware and the clouds.

- Linux with io_uring is a first-class target, not a later port. Every I/O abstraction has
  a Linux implementation, a no-OS implementation and a simulated one (see
  [plan/rules.md](plan/rules.md)), and Linux is where most development and debugging
  happens.
- Two build slots (Claude, 2026-12-14). Text-only work (research, decision drafts,
  reviews) runs beside both.
  1. **The showcase lane**, in this order; each part lands in `hello.cpp` as soon as
     what it needs is finished (the owner, 2026-12-14):
     1. 12g's decision record for the parts; (d) the `log` library, the display sink and
        hello-web logging through them; (b) time from NTP.
     2. The error page: 13j's T1, T2 and T6, then 12g's (b) async frames; 13j's T9,
        then 12g's (c) names in an image.
     3. (c) without h3: 13j's "HTTP/2's per-stream table" (under E8), ALPN h2 on the
        host's HTTPS, the X.509 DER writer, the self-signed certificate.
     4. (e): 11b's "IPv6 on the hosted sockets" (ahead of 11b's prototype; it does not
        wait for the verdict), the Linux host's mDNS part, then dual-stack hosts and
        `web::mdns` in hello.cpp.
     5. (a): 12d's `json`, then the binding.
     6. h3: 11b's prototype and verdict (moved forward; the verdict still comes before
        phase 11's HTTP/3, the owner, 2026-12-13), then phase 11's HTTP/3 with QPACK,
        its QPACK images, Alt-Svc on the server, and the single-protocol footprint
        check for h3.
     7. (f): one example; hello_web_https and hello_web_mdns deleted.
  2. **The M5 lane**, beside it: 13h's correctness questions (A5) first, then 13f in its
     file's order, then 13h's remaining backlog. When the showcase lane is free, it
     takes the order below.
- After the showcase, M5's criteria (`plan/milestones.md`, M5 definition) in this order:
  1. 13j's E6 and E8 to E11 (the tree exception-first, criterion 4).
  2. 13i, the heap (criterion 4). Its decision record first.
  3. 13f, then 13k (criteria 1 and 3). 13k's 4B and 5 items need 13f's PCIe, xHCI,
     SDIO and RP1 layers, and its Wi-Fi item its own crypto prerequisites.
  4. 13g (criterion 3: the code phases 14 and 15 run), its GICv3 and ACPI items first.
- Then every other phase before M5 (criterion 2), reorderable by interest, except:
  - 12d's rest: `compress`, `web`'s filters, OpenAPI and static files (on `fat`), the
    web-app rewrite on the router.
  - 12b's image and configuration items need `fat` and raw flash; its ACME client and
    OTLP sinks need `json` and 12g's `log`.
  - 12e comes after 13j and after phase 12's block and SD work.
  - 12f comes after 13j's E9 conversion of the stream sources, and before phase 11's
    connection pool, which is written on its factory concept.
  - 11c follows 11 and 11b. Its Windows items need the owner's VM.
  - 13c's Thread item needs 12c's multiple-interface item.
  - 13d's listening and ZO-fidelity items and 13e's ordering and bring-up are phase
    15's; neither blocks the software items.
  - Every item that needs the owner (approvals, the Windows VM runs, listening, root on
    this machine) is in phase 15 (M6), "The owner's items" (the owner, 2026-12-13).
  - Each phase starts with the items carried into it (open review findings, open items
    of merged ad-hoc branches).
- M5 is declared after `tools/ci.sh status last-line` passes on the tree that closes the
  last phase before it (that run also stands for M4's).
- Phases 14 (clouds, M7) and 15 (hardware, M6) come last, after M5, independently of each
  other. They write no new drivers or features: their code is in 13g and 13k (the
  owner, 2026-12-13).
- Standing work is in [plan/upkeep.md](plan/upkeep.md) and [plan/tools.md](plan/tools.md)
  (the tool requests from self-reviews, the ratchets, slow and load-sensitive tests). It
  belongs to no phase and gates no milestone; it takes a light slot when one is idle.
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
| **M3: Portable and constrained** (declared 2026-12-09) | The M1 application runs on a second architecture under QEMU, and a no-heap, no-OS coroutine application with bounded frame storage runs on an emulated microcontroller. | 8 |
| **M4: HTTPS** (declared 2026-12-13) | The M1 application serves HTTPS (TLS 1.3, the project's own stack) and plain HTTP at the same time, and a plaintext-only build contains no TLS code. See [M4 definition](plan/milestones.md#m4-definition). | 10 |
| M5: The hello-web showcase | hello-web complete, closed by its live dashboard page; with what it needs from 11 (HTTP/3), 11b, 12d and 13j. Declared after the last-line run, which also stands for M4's. See [the milestones after M4](plan/milestones.md#the-milestones-after-m4-the-owner-2026-12-17) (the owner, 2026-12-17). | 12g, 11, 11b, 12d, 13j |
| M6: hello-web performance | hello-web and every library on its path as fast and small as the design allows, measured on each host. | 12g, 12d, 11b, 11 |
| M7: Encrypted DNS in hello-web | EDNS(0), DNS over TLS, HTTPS and QUIC, used and shown by hello-web. | 11 |
| M8: Raspberry Pi drivers on QEMU and models | 13f and 13k's board preparation, after 13j's rest and 13i. | 13j, 13i, 13f, 13k |
| M9: Hyper-V and Windows | 13g's Hyper-V, 11c's Windows backends, then the owner's Windows machine. | 13g, 11c, 15 |
| M10–M17: One per hardware target | x86-64 bare metal, RP2350, ESP32, Pi 3B, Zero 2 W, 4B, 5, the GPSDO HAT (with 13 and 13e). | 15, 13k, 13, 13e |
| M18: The rest of the libraries | What no earlier milestone takes, placed by dependency, ahead of the clouds. | 11, 11c, 12b, 12c, 12d, 12e, 12f, 13, 13c, 13d, 13h |
| M19: Cloud VM service images | 13g's clouds on QEMU, then AWS and Azure with the owner's accounts. | 13g, 14 |
