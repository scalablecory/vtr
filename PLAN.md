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

Last updated: 2026-12-24. What changed is in [plan/history.md](plan/history.md).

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
| [11](plan/phase-11-http2-http3.md) | HTTP/2's remainder, QUIC and HTTP/3, for hello-web (**M5**) | Host, QEMU | In progress: `http2` and `quic` landed (the QUIC review's findings fixed); HTTP/2 over TLS (ALPN h2) and QUIC over the TLS library (interop with aioquic) landed and reviewed (findings fixed, one partial); HTTP/3 is open and waits for 11b's remaining contract adoption. Its DNS, cost, pool and WebSocket items moved to 11d, 12h and 11e (2026-12-17) |
| [11b](plan/phase-11b-io-model.md) | One I/O model: the prototype verdict (decision 0119), source/receive adoption, and IPv6 on hosted sockets (**M5**) | Host | In progress: selected adapter/native exchange source and capacity waits verified, and the HTTP server and its Linux example wait on them (decision 0122); application and image roots, receive parts, reader and hosted IPv6 gaps remain before HTTP/3 |
| [11c](plan/phase-11c-io-backends.md) | More I/O backends: Linux epoll (M18) | Host | Not started (split from 11b, 2026-12-13); its Windows items moved to 13g (2026-12-17) |
| [11d](plan/phase-11d-encrypted-dns.md) | Encrypted DNS in hello-web: EDNS(0), DNS over TLS, HTTPS and QUIC, used by its resolver and shown on its dashboard (**M7**) | Host, QEMU | Not started (split from 11, 2026-12-17) |
| [11e](plan/phase-11e-http-after-showcase.md) | Pooled connections across HTTP versions with Happy Eyeballs and Alt-Svc, WebSockets, BBR (M18) | Host | Not started (split from 11, 2026-12-17) |
| [12](plan/done/phase-12-storage.md) | Storage: block devices, NVMe, partitions, FAT, exFAT, raw flash | Host, QEMU | Done (closed 2026-12-14, the owner): block devices, nvme, partitions, FAT and exFAT landed and reviewed; raw flash moved to 13f, the rest to 12b, 13g and 13k |
| [12b](plan/phase-12b-operability.md) | Operability, hardening and security: diagnostics, telemetry, signed images and update, configuration, overload defence, soak; post-quantum key exchange and phase 10's carried security items (M18) | Host, QEMU | Not started (split from 12, 2026-12-13) |
| [12c](plan/phase-12c-local-network.md) | The local link and interfaces: mDNS querier, IPv4 link-local, IGMPv3, the multiple-interface decision, AF_XDP, a DHCPv4 server, external test evidence for the network libraries (M18) | Host | In progress (split from 12, 2026-12-13): IGMPv3 and IPv4 link-local landed 2026-12-16 (`linklocal`, the hosts' fallback, `hello_web_link_local_qemu`) |
| [12d](plan/phase-12d-application-libraries.md) | Application libraries: `compress`, `json`, `charconv`, `web` (M18; its server-sent events in 12g, its routing speed and head costs in 12h) | Host | In progress (split from 12, 2026-12-13): `uri`, the routing core, coroutine handlers, the host compositions with `vtr_app` and the run command landed and reviewed |
| [12e](plan/phase-12e-transactional-store.md) | A transactional store: files, ordered collections and embedding collections in one optimistic transaction (M18) | Host, QEMU | Not started (added 2026-12-13; the design is decided in [design/txstore.md](design/txstore.md), the decision record is its first item) |
| [12f](plan/phase-12f-proxies.md) | Proxies: one connection factory concept for direct, SOCKS5 and HTTP CONNECT connects (each a stream), proxy servers, and the `http` client on the factory (M18) | Host, QEMU | Started (added 2026-12-14, the owner): decision 0106 drafted and the owner's answers recorded |
| [12g](plan/phase-12g-showcase.md) | The hello-web showcase: one example with every HTTP version, NTP time, JSON in and out, IPv6 and mDNS, a self-signed certificate, the event log on the console and display, and the error page with async frames, closed by a live dashboard; with what it takes from 12d and 13j (**M5**; first in the order) | Host, QEMU | In progress: JSON, NTP, logging, the dashboard, prompt capture HTTP and exception trace lifetime landed; HTTP/3, other traces, integration and validation remain open |
| [12h](plan/phase-12h-showcase-performance.md) | hello-web performance and security diagnostics: pools and arenas, buffer rings and multishot, routing and head costs, benchmarks, the showcase's numbers, deferred HTTPS investigation (**M6**) | Host, QEMU | Started: decision 0113's items (a) to (h) and routing-speed work landed; remaining costs open; owner moved security-related diagnostics here for another agent (2026-12-19) |
| [12i](plan/phase-12i-application-framework.md) | The application framework: one composition class with application services and settings, the framework's defects, filters, errors, streamed responses, an outgoing client, the clock in `ntp`, `vtr::app` below `web`, proved by a second example, the collector (**M5b**) | Host, QEMU | Not started (added 2026-12-23 from `plan/adhoc/app-host-proposal.md`, the owner placing it after M5) |
| [12l](plan/phase-12l-usage.md) | Usage for every library: a guide and tested real-world examples for each component of `libraries/` and `hal/`, each graded shippable or informed demo by a rubric (**M5c**) | Host | In progress (added 2026-12-23, the owner): the tool, template, index and kept-current check landed (batch 0); no guide yet, three pilots are next |
| [12m](plan/phase-12m-apis-from-examples.md) | APIs from their examples: each component 12l grades informed demo reshaped until its target example is concise and understandable, callers converted, regraded (**M5c**) | Host, QEMU | Defects that the guides found are being fixed (since 2026-12-24); no API reshaped yet (added 2026-12-23, the owner) |
| [12n](plan/phase-12n-board-support.md) | Board support pages: per board, a generated table of every component it uses and its level (tested, emulated, modeled, unfinished, unstarted), a maturity tracker (**M5c**) | Host | In progress (added 2026-12-23, the owner): all twelve boards have a page, and Hyper-V's has the first runs recorded on a board; the other boards' runs wait for their hardware |
| [12o](plan/phase-12o-theme-studio.md) | The theme studio: a static page running the theme library as WebAssembly, where a theme is made visually and given as C++ (**M5c**) | Host, browser | In progress (added 2026-12-24, the owner): the page works in a browser; what is left is in the phase's file |
| [12q](plan/phase-12q-website.md) | The website: a static showcase of vtr for GitHub Pages, generated from the tree, with vtr's own code running in the page and the theme studio as one of its pages (**M5c**) | Host, browser | In progress (added 2026-12-25, the owner); putting it online is the owner's step |
| [12p](plan/phase-12p-dithered-pictures.md) | Dithered pictures: error diffusion in linear light from any color space, and palettes fitted to be dithered, together a 16-bit XYZ picture as 256 colors (M18) | Host | Not started (researched and planned 2026-12-24, the owner's request) |
| [12j](plan/phase-12j-number-formatting.md) | Compile-time formats in `charconv`: every length first, then independent writes, two numbers at once, on faster integer and fixed-double writers; from the review of the owner's simd-charconv (**M6**) | Host, QEMU | In progress (2026-12-23): only the uProf tool is built; the formats wait for item 1's experiment |
| [12k](plan/phase-12k-review-speed-findings.md) | Speed, from the whole-repository review: the missing measurements first, then AES-GCM, the images' memory functions, large answers, idling, signing and smaller costs, each ended by its own number if the gain is not there (**M6**) | Host, QEMU | In progress: AES-GCM on the CPU's instructions (item 2) and Huffman decoding by table (9) landed, signing (6) is next; 3 and 11 wait for M5's last line |
| [13](plan/phase-13-precision-time.md) | Precision time, the network protocols: a multi-source NTP client that converges like chrony or better, NTP interleaved mode, NTPv5, NTS, PTP (M18) | Host, QEMU | In progress: the full NTP client and oscillator statistics landed; PPS, GNSS and the disciplining twin moved to 13e (2026-12-17) |
| [13b](plan/done/phase-13b-emulated-devices.md) | Boards on emulation: the boot path, the devices the compositions use (USB, SD, GEM, Intel NICs) and the M1 app on QEMU `raspi3b`, `xlnx-zcu102` and `q35` (**M5**, with 13f) | Host, QEMU | Items complete (2026-12-13): the M1 app on raspi3b (Pi 3B, Zero 2 W, the 3B's LAN9514 build), xlnx-zcu102's GEM and q35's e1000e and igb, each with its twin and footprint gate; gaps moved to 13f and 15. Done (closed 2026-12-14, the owner: its last-line and review conditions are M5's own) |
| [13h](plan/phase-13h-workability.md) | Agent workability: the agent-workability review's findings (AW-1 to AW-44) as work, in waves that fan out across agents: true documents, the instructions restructured, checks and ratchets, structural code work, measuring (M18; its driver correctness questions moved to 13f) | Host | In progress (added 2026-12-13, the owner): waves A to C, the header splits (storage, drivers, network protocols), five tool batches and `tools/plan.py` landed; its standing tool requests and splits moved to `plan/tools.md` and `plan/upkeep.md` (2026-12-14) |
| [13f](plan/phase-13f-peripheral-drivers.md) | The drivers no composition needs, on QEMU and register models: the BCM2837 peripherals, serial-bus concepts, PCIe enumeration, xHCI, SDIO, SPI NOR, RP1, RP2350 blocks (**M8**) | Host, QEMU | Started: the GPIO, SPI, I²C, I²S and PWM concepts (simulated); partial (no review yet): PCIe enumeration on virt, xHCI on qemu-xhci, and the BCM2837's GPIO, clocks, thermal, revision, framebuffer, BSC I²C, SPI0, AUX SPI and DMA on raspi3b (PCM/I²S, PWM and GPCLK open) |
| [13g](plan/phase-13g-virtual-machines.md) | Hyper-V and Windows: the enlightenments, VMBus, NetVSC, StorVSC and the `hyperv-x86_64` composition on QEMU/KVM and a simulated host; the Windows toolchain, IOCP, Registered I/O and I/O rings under Wine; then the owner's Windows machine (**M9**) | Host, QEMU, Windows VM | Started (split from 13b, 2026-12-13): decision 0200 and the enlightenments landed (2026-12-22, from the owner's Windows PC); the Windows items came from 11c and 15 |
| [13i](plan/phase-13i-general-heap.md) | A general-purpose heap, available to no-OS code where a heap fits (pools and arenas stay preferred where performance calls for them): per-core heaps, huge pages where the CPU has them, a hardened default, a `pmr` resource, a Linux `malloc` shim for testing, a coalescing native page allocator (**M8**) | Host, QEMU | Started (added 2026-12-13, the owner): decision 0205 (auto-accepted), the first page and its footprint gate, and the memory-provider contract's paging additions landed (2026-12-22, from the owner's Windows PC) |
| [13j](plan/phase-13j-exceptions.md) | vtr designed around C++ exceptions, with RTTI, in every build: an in-tree no-OS unwinder and runtime with type info and `dynamic_cast`, propagation through coroutines, values kept for non-failures and line-rate input, every library converted by layer (**M8**, first; the traces hello-web needs are in 12g) | Host, QEMU | In progress (added 2026-12-13, the owner): the decision, the in-tree runtime and unwinder, coroutine propagation, the error kinds, E1 to E7 and E8's packet devices landed; E8's streams, the traces T4, T5, T7, T8 and T10 (decision 0107) and E9 open; T1, T2, T3, T6 and T9 moved to 12g (2026-12-17) |
| [13k](plan/phase-13k-hardware-ready.md) | Hardware-ready: every driver, composition and test phase 15 needs that needs no hardware, written against QEMU or models built from the best references, with each model's uncertain points listed for the board (**M8**; its x86-64 item in 15) | Host, QEMU | Started (added 2026-12-13, the owner's definition of the old M6): the quiet-machine benchmark numbers moved here landed (2026-12-16); the board items are not started |
| [13c](plan/phase-13c-radio.md) | Radio networks on simulation: a packet-radio contract and simulated medium, MeshCore over LoRa, a Bluetooth LE host stack, Thread, Matter, Zigbee (M18) | Host, QEMU | Not started (added 2026-12-11; Matter and Zigbee added 2026-12-13) |
| [13d](plan/phase-13d-audio.md) | Contour audio to a measured product: bass-preset and alias measurements, quiet CPU baselines, the general streaming contracts, listening-selected sound targets, `contour` as an effect in Windows' own audio path (an EFX APO), the owner's listening (M18) | Host | Started: eleven experimental `media` audio components and the `contour-wav` application landed from the ad-hoc branch (2026-12-12); its open items carried (counts in "What's left") |
| [13e](plan/phase-13e-gpsdo-hat.md) | The GPSDO HAT for the Raspberry Pi: BOM, schematic and routed board ready to order, the RP2350 firmware as a vtr image with its twin, the update paths, the PPS, GNSS and disciplining-twin items from phase 13, then its bring-up on the bench (**M17**) | Host, QEMU, Hardware | Started: the HAT's libraries, drivers, firmware composition and twin, and its schematic and placement, landed from the ad-hoc branch (2026-12-12, incomplete); routing, reviews and the other open items left (counts in "What's left") |
| [14](plan/phase-14-clouds.md) | Cloud VM service images: decision 0036's Arm items, virtio-console, microvm and the clouds' code (ENA, MANA, images, metadata clients, `uring` NIC features) on QEMU, then AWS and Azure instances and the measurements that need a cloud host's NIC (**M19**) | Host, QEMU, Cloud accounts | Started: one part of decision 0036's items landed in 13g (`pl011` and `gicv2` moved); 13g's clouds section and VM targets moved here (2026-12-17) |
| [15](plan/phase-15-hardware.md) | Hardware bring-up: the method every target follows, and x86-64 bare metal (a real Intel NIC, the 6c platform checks, NUMA); no new drivers (**M10**) | Hardware | Not started (split per target, 2026-12-17) |
| [15b](plan/phase-15b-rp2350.md) | RP2350 bring-up, both core types (**M11**) | Hardware | Not started (split from 15, 2026-12-17) |
| [15c](plan/phase-15c-esp32.md) | ESP32 bring-up, the ESP32-C3 first (**M12**) | Hardware | Not started (split from 15, 2026-12-17) |
| [15d](plan/phase-15d-rpi-3b.md) | Raspberry Pi 3B bring-up, and the Arm checks any board answers (**M13**) | Hardware | Not started (split from 15, 2026-12-17) |
| [15e](plan/phase-15e-rpi-zero-2w.md) | Raspberry Pi Zero 2 W bring-up (**M14**) | Hardware | Not started (split from 15, 2026-12-17) |
| [15f](plan/phase-15f-rpi-4b.md) | Raspberry Pi 4B bring-up (**M15**) | Hardware | Not started (split from 15, 2026-12-17) |
| [15g](plan/phase-15g-rpi-5.md) | Raspberry Pi 5 bring-up (**M16**) | Hardware | Not started (split from 15, 2026-12-17) |
| [15h](plan/phase-15h-zcu102.md) | ZynqMP (ZCU102) bring-up, which no hardware milestone names (M18 until the owner places it) | Hardware | Not started (split from 15, 2026-12-17) |

## What's left

Generated from the phase files' checkboxes by `tools/plan.py write`; `tools/ci.sh deps`
fails when it is stale. The status sentences above are written by hand; a "Not started"
row over ticked items is marked here.

<!-- generated by tools/plan.py: do not edit by hand -->
40 phase files open: 654 open, 869 open sub-items, 1884 ticked. Each lists its first 3 open items (a ticked one has open gaps); `tools/plan.py left [PHASE...] [--depth 2]` lists them all.

- [11](plan/phase-11-http2-http3.md): 4 open, 9 open sub-items, 110 ticked (the first 3 of 4 below)
  - HTTP/2 with HPACK, flow control, stream limits and prioritization. (2 open sub-items)
  - quic: transport, streams, recovery, congestion control, migration. (2 open sub-items)
  - HTTP/3 with QPACK. (3 open sub-items)
- [11b](plan/phase-11b-io-model.md): 0 open, 1 open sub-items, 52 ticked
  - (ticked) L2. uring and the simulation backend grow their operation tables: (1 open sub-item)
- [11c](plan/phase-11c-io-backends.md): 1 open, 0 open sub-items, 0 ticked
  - A Linux epoll backend, passing the same contract suites, with a benchmark...
- [11d](plan/phase-11d-encrypted-dns.md): 7 open, 3 open sub-items, 0 ticked (the first 3 of 7 below)
  - hello-web's resolver on encrypted DNS:
  - Security: lookups of one name at once send a query each, which multiplies a...
  - EDNS(0) (RFC 6891) in dns, beside the TCP fallback, followed by DNS over TLS...
- [11e](plan/phase-11e-http-after-showcase.md): 4 open, 5 open sub-items, 0 ticked (the first 3 of 4 below)
  - Protocol negotiation and pooled connections across versions, with per-core... (3 open sub-items)
  - BBR-family congestion control, WebSockets; WebTransport as standards mature. (1 open sub-item)
  - External test evidence (plan/rules.md, GAP-35 to GAP-37), each landing with...
- [12b](plan/phase-12b-operability.md): 10 open, 10 open sub-items, 0 ticked (the first 3 of 10 below)
  - Production operability: (10 open sub-items)
  - telemetry histograms and tracing (architecture sections 5 and 12; GAP-7).
  - Slow-sender and connection-exhaustion defence (scheduled by the owner...
- [12c](plan/phase-12c-local-network.md): 7 open, 29 open sub-items, 8 ticked (the first 3 of 7 below)
  - Zero configuration on the local link (GAP-11, GAP-12, GAP-14). (8 open sub-items)
  - More than one interface (GAP-13): (1 open sub-item)
  - AF_XDP as a packet device in hal/linux (GAP-7).
- [12d](plan/phase-12d-application-libraries.md): 5 open, 39 open sub-items, 72 ticked (the first 3 of 6 below)
  - compress: inflate first (a client must accept what servers send), deflate...
  - (ticked) json: a streaming reader and writer that don't allocate (RFC 8259), useful... (1 open sub-item)
  - charconv (the owner, 2026-12-15): (7 open sub-items)
- [12e](plan/phase-12e-transactional-store.md): 17 open, 3 open sub-items, 0 ticked (the first 3 of 17 below)
  - 1. Decision record (the next free number; - Governs: the new directories):
  - 2. reduce: the concept, the scalar reference with its fixed summation order...
  - 3. txstore skeleton (the new-library layout) with the format:
- [12f](plan/phase-12f-proxies.md): 12 open, 0 open sub-items, 1 ticked (the first 3 of 12 below)
  - The direct factories on the concept:
  - SOCKS5 client as a factory over an inner factory (RFC 1928; username and...
  - SOCKS4 and SOCKS4a clients and servers (the owner, 2026-12-14; decision 0106...
- [12g](plan/phase-12g-showcase.md): 4 open, 38 open sub-items, 354 ticked (the first 3 of 6 below)
  - hello-web, the full demo (the owner, 2026-12-14): (33 open sub-items)
  - (b) async frames in the page (decision 0107 items 1 to 3; 13j's T1 and T2): (2 open sub-items)
  - (ticked) (c) names in an image (decision 0107 item 10; 13j's T9): (1 open sub-item)
- [12h](plan/phase-12h-showcase-performance.md): 124 open, 72 open sub-items, 125 ticked (the first 3 of 132 below)
  - R1. HTTP/2 connection storage at run time: (1 open sub-item)
  - R2. Native-stack tables:
  - R3. TLS's per-connection tls_slot sizes (ClientHello reassembly 8 KiB, chain...
- [12i](plan/phase-12i-application-framework.md): 12 open, 23 open sub-items, 4 ticked (the first 3 of 13 below); the status row says "Not started"
  - 1. The collector's source, in examples/collector/, written first as a... (1 open sub-item)
  - 2. A decision record amending decisions 0104 (host options), 0108 (items 8...
  - 3. B1, what is wrong ("B1: fix what is wrong"), each with a test that fails... (5 open sub-items)
- [12l](plan/phase-12l-usage.md): 6 open, 21 open sub-items, 173 ticked (the first 3 of 13 below)
  - First programs that meet something real. (6 open sub-items)
  - (ticked) Batch 0, the machinery: (1 open sub-item)
  - Batch 2, I/O and the runtime's corners: (2 open sub-items)
- [12m](plan/phase-12m-apis-from-examples.md): 113 open, 175 open sub-items, 429 ticked (the first 3 of 145 below)
  - Shared: a finished layer over the protocols, and a user for each layer. (31 open sub-items)
  - One item per component 12l grades "informed demo", added by 12l's batch...
  - Shared: the errors of a small library say what happened. (1 open sub-item)
- [12n](plan/phase-12n-board-support.md): 1 open, 4 open sub-items, 8 ticked
  - Batch 1, the machinery and the pages: (4 open sub-items)
- [12o](plan/phase-12o-theme-studio.md): 6 open, 20 open sub-items, 29 ticked (the first 3 of 6 below)
  - The WebAssembly host layer and preset, with color and theme building and... (3 open sub-items)
  - The studio page (examples/, an application). (12 open sub-items)
  - Tests: (1 open sub-item)
- [12q](plan/phase-12q-website.md): 4 open, 15 open sub-items, 36 ticked (the first 3 of 11 below)
  - (ticked) A rough first page for the owner to see, on this PC, before the work around it: (1 open sub-item)
  - (ticked) Quality, checked and not only looked at: (2 open sub-items)
  - Publishing: a GitHub Actions workflow that builds and checks the site and... (1 open sub-item)
- [12p](plan/phase-12p-dithered-pictures.md): 8 open, 15 open sub-items, 0 ticked (the first 3 of 8 below)
  - 1. The experiment, thrown away afterwards; its numbers go into item 3's record. (6 open sub-items)
  - 2. The score, as a test tool that both libraries use:
  - 3. The decision record:
- [12j](plan/phase-12j-number-formatting.md): 7 open, 7 open sub-items, 3 ticked (the first 3 of 7 below)
  - 1. The full experiment, go or no-go, on a quiet machine under the measure... (6 open sub-items)
  - 2. The integer writer:
  - 3. The formatter for integers and strings, its decision record, and...
- [12k](plan/phase-12k-review-speed-findings.md): 9 open, 18 open sub-items, 9 ticked (the first 3 of 12 below)
  - 1. The missing measurements (WR-T1). (3 open sub-items)
  - (ticked) 2. AES-GCM on the CPU's instructions hashes four blocks for each reduction... (2 open sub-items)
  - 3. Memory functions in images (WR-H16, WR-H4).
- [13](plan/phase-13-precision-time.md): 8 open, 12 open sub-items, 29 ticked (the first 3 of 10 below)
  - (ticked) A full NTP client: (2 open sub-items)
  - The review of phase 13 (plan/reviews/2026-12-11-p13-time.md, 2026-12-11; 15...
  - Interleaved mode ("xleave", draft-ietf-ntp-interleaved-modes): (1 open sub-item)
- [13h](plan/phase-13h-workability.md): 37 open, 66 open sub-items, 64 ticked (the first 3 of 46 below)
  - Approvals (from 13h's "Approvals"): (3 open sub-items)
  - (ticked) D21: re-point the sixteen rfc9293.md rows that cite next_output. (1 open sub-item)
  - (ticked) C14: the decision template's "Governs:" line, backfilled by script; numbered... (3 open sub-items)
- [13f](plan/phase-13f-peripheral-drivers.md): 26 open, 81 open sub-items, 113 ticked (the first 3 of 43 below)
  - (ticked) A console whose peer stops reading does not stop the image, on the PL011... (1 open sub-item)
  - (ticked) SDHOST, the BCM2835's other SD controller, by programmed I/O (hal/bcm2835's... (3 open sub-items)
  - (ticked) exfat_repair_fuzz and fat_repair_fuzz check that a repair keeps the data... (1 open sub-item)
- [13g](plan/phase-13g-virtual-machines.md): 6 open, 61 open sub-items, 100 ticked (the first 3 of 14 below)
  - (ticked) VMBus (decision 0201, hal/hyperv): (1 open sub-item)
  - (ticked) NetVSC with RNDIS, as a packet device, passing the packet-device contract... (11 open sub-items)
  - StorVSC as a block_device, passing the block contract suite against the... (2 open sub-items)
- [13i](plan/phase-13i-general-heap.md): 9 open, 22 open sub-items, 41 ticked (the first 3 of 15 below)
  - No-OS wiring:
  - (ticked) Memory-provider contract: (2 open sub-items)
  - (ticked) The heap: 2 MiB segments aligned to the huge page (smaller, configurable, on... (2 open sub-items)
- [13j](plan/phase-13j-exceptions.md): 10 open, 64 open sub-items, 70 ticked (the first 3 of 15 below)
  - (ticked) E3. The DWARF unwinder (CFI parser and row interpreter, .eh_frame_hdr... (2 open sub-items)
  - (ticked) E4. The personality routine, LSDA parser, __cxa_* layer, per-core pool and... (2 open sub-items)
  - At E9's start, research/exceptions-api-conventions/survey.py moves to a new...
- [13k](plan/phase-13k-hardware-ready.md): 27 open, 9 open sub-items, 16 ticked (the first 3 of 28 below)
  - 1. Decision record:
  - 2. A bring-up image per board, built from the 13b validation image.
  - 3. The real-hardware tests written and passing where they can run:
- [13c](plan/phase-13c-radio.md): 9 open, 12 open sub-items, 0 ticked (the first 3 of 9 below)
  - A decision record for the new library area (radio, or another name), as...
  - Foundations (GAP-21): (4 open sub-items)
  - MeshCore (GAP-25):
- [13d](plan/phase-13d-audio.md): 38 open, 30 open sub-items, 34 ticked (the first 3 of 40 below)
  - Compare the supplied bass preset (120 Hz band, 20 ms detection, 5 ms relief...
  - Prepare the comparative listening of the feedforward dynamic band and onset...
  - Bass dynamics (decision 0085) to implemented:
- [13e](plan/phase-13e-gpsdo-hat.md): 39 open, 3 open sub-items, 3 ticked (the first 3 of 41 below)
  - Merge ghat-outputs (L6; last commit b95a21ac; worktree...
  - No HAT component has had its fresh-session adversarial review.
  - (ticked) Benchmarks on a quiet machine: (2 open sub-items)
- [14](plan/phase-14-clouds.md): 19 open, 1 open sub-items, 1 ticked (the first 3 of 19 below)
  - Open items of decision 0036, carried from phase 8 (the Arm cloud hosts of...
  - virtio-console:
  - MicroVM targets on QEMU's microvm machine: (1 open sub-item)
- [15](plan/phase-15-hardware.md): 8 open, 0 open sub-items, 0 ticked (the first 3 of 8 below)
  - The bring-up image on an x86-64 machine, to its last step.
  - The compositions and contract suites on the machine, and the DMA...
  - Cycle and latency costs on the machine, with 13k item 4's harness (the list...
- [15b](plan/phase-15b-rp2350.md): 8 open, 0 open sub-items, 0 ticked (the first 3 of 8 below)
  - The bring-up image on the RP2350, to its last step.
  - The compositions and contract suites on the RP2350, and the DMA...
  - Cycle and latency costs on the RP2350, with 13k item 4's harness (phase 15's...
- [15c](plan/phase-15c-esp32.md): 4 open, 0 open sub-items, 0 ticked (the first 3 of 4 below)
  - The bring-up image on the ESP32, to its last step.
  - The compositions and contract suites on the ESP32, and the DMA...
  - Cycle and latency costs on the ESP32, with 13k item 4's harness (phase 15's...
- [15d](plan/phase-15d-rpi-3b.md): 13 open, 1 open sub-items, 0 ticked (the first 3 of 13 below)
  - The bring-up image on the 3B, to its last step.
  - The compositions and contract suites on the 3B, and the DMA...
  - Cycle and latency costs on the 3B, with 13k item 4's harness (phase 15's list).
- [15e](plan/phase-15e-rpi-zero-2w.md): 8 open, 0 open sub-items, 0 ticked (the first 3 of 8 below)
  - The bring-up image on the Zero 2 W, to its last step.
  - The compositions and contract suites on the Zero 2 W, and the DMA...
  - Cycle and latency costs on the Zero 2 W, with 13k item 4's harness (phase...
- [15f](plan/phase-15f-rpi-4b.md): 10 open, 0 open sub-items, 0 ticked (the first 3 of 10 below)
  - The bring-up image on the 4B, to its last step.
  - The compositions and contract suites on the 4B, and the DMA...
  - Cycle and latency costs on the 4B, with 13k item 4's harness (phase 15's list).
- [15g](plan/phase-15g-rpi-5.md): 10 open, 0 open sub-items, 0 ticked (the first 3 of 10 below)
  - The bring-up image on the 5, to its last step.
  - The compositions and contract suites on the 5, and the DMA, cache-coherency...
  - Cycle and latency costs on the 5, with 13k item 4's harness (phase 15's list).
- [15h](plan/phase-15h-zcu102.md): 4 open, 0 open sub-items, 0 ticked (the first 3 of 4 below)
  - The bring-up image on a ZynqMP board, to its last step.
  - The compositions and contract suites on the board, and the DMA...
  - Verify what emulation could not show (moved from 13b on 2026-12-13), on the...
<!-- end generated -->

## No blocking on hardware

Every phase but the bring-up phases (15 to 15h), 13e's bench section, 13g's
owner's-Windows-machine section and 14's instances needs nothing but a development
machine and QEMU; so do milestones M1 to M8 (13g's Windows backends are developed under
Wine, and the owner's Windows VM is the authority in M9). Every exit criterion in those
phases is checked by a test that runs in CI on emulated or simulated devices.

Each hardware target is brought up only after its drivers are done on QEMU or against
register models, one target per milestone (M10 to M17), and as much as possible is stood
up on QEMU first (the owner's direction, 2026-12-09, reordered 2026-12-17). Phase 13f
(after 13b) therefore runs every driver that has a QEMU device model, and gives every
other block with a public register specification a simulated register model; 13k writes
the parts known only from references, the board compositions and the bring-up images (the
13f, 13k and 15 boundary in `plan/rules.md`). The bring-up phases (15 to 15h) are left
with verifying on boards what emulation and the models stood in for.

The bring-up phases, the owner's Windows machine (13g) and the cloud instances (14)
depend on things that may not be available (the owner's hardware, a Hyper-V host, cloud
accounts). Nothing in an earlier milestone may wait on them. When a design question can
only be settled on real hardware (non-coherent DMA, real interrupt timing), the earlier
phase records the assumption and moves on; the board's bring-up phase verifies it.

## Ordering

The milestones set the order (the owner, 2026-12-17;
[plan/milestones.md](plan/milestones.md#the-milestones-after-m4-the-owner-2026-12-17)): M5
the hello-web showcase, M5b the application framework (the owner, 2026-12-23), M5c usage
and APIs for every library (the owner's phases, 2026-12-23, placed by the lead), M6 its
performance, M7 encrypted DNS, M8 the Raspberry Pi drivers on QEMU, M9 Hyper-V and
Windows, M10 to M17 one per hardware target (their order is the owner's to change), M18
the rest of the libraries, M19 the cloud images. Each open phase belongs to one milestone
(the milestone table below), so `tools/plan.py left --milestone MN` lists what a milestone
has left. The owner's priority of 2026-12-14, the hello-web showcase first and complete,
is M5.

- Linux with io_uring is a first-class target, not a later port. Every I/O abstraction has
  a Linux implementation, a no-OS implementation and a simulated one (see
  [plan/rules.md](plan/rules.md)), and Linux is where most development and debugging
  happens.
- Two build slots (Claude, 2026-12-14). Text-only work (research, decision drafts,
  reviews) runs beside both. Both take M5's work while it lasts; then a free slot takes
  the earliest milestone's next item, so that no later milestone's work runs ahead of an
  earlier one's.
  1. **The showcase lane (M5)**, in this order; each part lands in `hello.cpp` as soon as
     what it needs is finished (the owner, 2026-12-14):
     1. 12g's decision record for the parts; (d) the `log` library, the display sink and
        hello-web logging through them; (b) time from NTP.
     2. The error page: 13j's T1, T2 and T6 (in 12g since 2026-12-17), then 12g's (b)
        async frames; T9, then 12g's (c) names in an image.
     3. (c) without h3: 13j's "HTTP/2's per-stream table" (under E8), ALPN h2 on the
        host's HTTPS, the X.509 DER writer, the self-signed certificate.
     4. (e): 11b's "IPv6 on the hosted sockets" (ahead of 11b's prototype; it does not
        wait for the verdict), the Linux host's mDNS part, then dual-stack hosts and
        `web::mdns` in hello.cpp.
     5. (a): 12d's `json`, then the binding.
     6. (i), the live dashboard: 12d's server-sent events (in 12g since 2026-12-17)
        first, then the page, its panels and its tests.
     7. h3: 11b's prototype and verdict (moved forward; the verdict still comes before
        phase 11's HTTP/3, the owner, 2026-12-13), then phase 11's HTTP/3 with QPACK,
        its QPACK images and Alt-Svc on the server. (The single-protocol footprint check
        for h3 is M6's, in 12h.)
     8. (f): one example; hello_web_https and hello_web_mdns deleted; the Linux host's
        ctest.
  2. **The second lane (M5)**, beside it, ahead of what the showcase lane needs: 11b's
     prototype (its measurements in the machine's quiet windows), phase 11's HTTP/2
     remainder and QUIC's partial rows, 13j's T3, and 11b's IPv6 gaps. When M5 leaves
     it free, it takes 12h's (M6) items that touch no code the showcase lane is
     changing.
- Within the later milestones:
  - **M6 (12h, 12j):** security-related diagnostics deferred by the owner for another
    agent; the showcase's numbers first for performance, as the baseline; then the pool
    items (i) and (j) in decisions 0113's and 0114's order; buffer rings and multishot
    (the contract itself is adopted in 11b, before HTTP/3); routing and head costs; the
    compile-time formats (12j); then the numbers again.
  - **M7 (11d):** EDNS(0) and DNS over TLS, then DNS over HTTPS and QUIC, then
    hello-web's resolver and its dashboard panel.
  - **M8:** 13j's E6 and E8 to E11 first (the tree exception-first, so no driver is
    written twice), then 13i (its decision record first), then 13f in its file's order
    (13h's two driver correctness questions, now in it, first), then 13k. 13k's 4B and 5
    items need 13f's PCIe, xHCI, SDIO and RP1 layers, and its Wi-Fi item its own crypto
    prerequisites.
  - **M9 (13g):** Hyper-V on QEMU/KVM and the simulated host, and the Windows backends
    under Wine; then the owner's Windows machine.
  - **M10 to M17 (15 to 15g, 13e):** each target's bring-up phase, by phase 15's
    method, with the owner's hardware. They write no new drivers or features: their
    code is in 13f and 13k (the owner, 2026-12-13). The HAT (M17) comes after a Pi to
    carry it.
  - **M18**, reorderable by interest, except:
    - 12d's rest: `compress`, `web`'s filters, OpenAPI and static files (on `fat`), the
      web-app rewrite on the router.
    - 12b's image and configuration items need `fat` and raw flash (13f, M8); its ACME
      client and OTLP sinks need `json` and 12g's `log`.
    - 12e comes after 13j and after phase 12's block and SD work.
    - 12f comes after 13j's E9 conversion of the stream sources, and before 11e's
      connection pool, which is written on its factory concept.
    - 11c (epoll) follows 11 and 11b.
    - 13c's Thread item needs 12c's multiple-interface item.
    - 15h waits on the owner's answer whether a ZynqMP board is a target.
    - Each phase starts with the items carried into it (open review findings, open
      items of merged ad-hoc branches).
  - **M19 (14):** its part on QEMU first, decision 0036's GICv3 and ACPI items first;
    then the instances, with the owner's accounts.
- Items that need the owner (approvals, the Windows machine, listening, root on this
  machine, a board) sit in their milestone's phase, in a section of their own, so the
  work around them is done first (`plan/rules.md`, "Phases follow the milestones").
- M5 is declared after `tools/ci.sh status last-line` passes on the tree that closes its
  last phase (that run also stands for M4's).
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
| M5: The hello-web showcase | hello-web complete, closed by its live dashboard page; with what it needs from 11 (HTTP/3), 11b, 12d and 13j (the last two's items in 12g). Declared after the last-line run, which also stands for M4's. See [the milestones after M4](plan/milestones.md#the-milestones-after-m4-the-owner-2026-12-17) (the owner, 2026-12-17). | 12g, 11, 11b |
| M5b: The application framework | A second application, the collector, builds from one source on every host with authentication, a background job and settings, and a guide takes a newcomer to a running service; the framework's defects fixed (the owner, 2026-12-23, placing it after M5 and before M6). | 12i |
| M5c: Usage and APIs | Every library has a usage guide and tested real-world examples, graded shippable or informed demo; each informed demo's API reshaped from its target example, or closed with its reason; every board has a generated support page; the theme studio runs the theme library in the browser; a website shows it all (the owner's phases, 2026-12-23 to 2026-12-25; placed after M5b by the lead). | 12l, 12m, 12n, 12o, 12q |
| M6: hello-web performance and security diagnostics | hello-web and every library on its path as fast and small as the design allows, measured on each host; deferred security-related diagnostics, including the HTTPS investigation. | 12h, 12j, 12k |
| M7: Encrypted DNS in hello-web | EDNS(0), DNS over TLS, HTTPS and QUIC, used and shown by hello-web. | 11d |
| M8: Raspberry Pi drivers on QEMU and models | 13f and 13k's board preparation, after 13j's rest and 13i. | 13j, 13i, 13f, 13k |
| M9: Hyper-V and Windows | 13g's Hyper-V, the Windows backends, then the owner's Windows machine. | 13g |
| M10: x86-64 bare metal | A real Intel NIC, the 6c platform checks, NUMA on a large server. | 15 |
| M11: RP2350 | Both core types on the real chip. | 15b |
| M12: ESP32 | The port on a real part. | 15c |
| M13: Raspberry Pi 3B | Its bring-up with its firmware entry, Wi-Fi and Bluetooth, multimedia last. | 15d |
| M14: Raspberry Pi Zero 2 W | The same, on the Zero 2 W. | 15e |
| M15: Raspberry Pi 4B | The same, on the 4B. | 15f |
| M16: Raspberry Pi 5 | The same, on the 5. | 15g |
| M17: The GPSDO HAT | The HAT's board and firmware, the precision time it needs from phase 13, then the board on the bench. | 13e |
| M18: The rest of the libraries | What no earlier milestone takes, placed by dependency, ahead of the clouds. | 11c, 11e, 12b, 12c, 12d, 12e, 12f, 12p, 13, 13c, 13d, 13h, 15h |
| M19: Cloud VM service images | 13g's clouds (now in 14) on QEMU, then AWS and Azure with the owner's accounts. | 14 |
