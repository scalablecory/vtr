# Plan

vtr's roadmap: what is worked on now, what waits for the owner, the milestones in their
order, and a line for each open phase. Last updated: 2026-12-28.

- An agent with one item to do runs `tools/plan.py start "FIRST LINE"`: the page has the
  milestone's goal, what holds for the item, the item and who claims what.
- [plan/rules.md](plan/rules.md) binds every phase; [plan/claims.md](plan/claims.md) says
  who works on what; [plan/milestones.md](plan/milestones.md) defines the milestones.
- [plan/done/](plan/done/README.md) has the finished phases, where the items of closed
  ones went, and the milestones' old numbers. [plan/history.md](plan/history.md) says what
  landed.
- [plan/upkeep.md](plan/upkeep.md) and [plan/tools.md](plan/tools.md) are standing work
  that gates no milestone; [plan/decisions-and-risks.md](plan/decisions-and-risks.md) has
  what is undecided; [plan/reviews/](plan/reviews/README.md) the reviews that items cite;
  [plan/adhoc/](plan/adhoc/README.md) work outside the roadmap, and design notes.

## Now

**M6, the first performance loop** (phases 12r and 16; the owner's request is [the
benchmarking round](plan/briefs/benchmarking-round.md)). The suite is being finished on
the Windows PC; the Linux lead is woken when phase 16's item 12 is there. While M6 waits
for anything, M7 and M8 go on.

## What waits for the owner

None of it holds up a milestone: until it is answered, a page says "not measured" and the
work goes on. The items are in each phase's "The owner's part".

| What | Unlocks | Phase |
|---|---|---|
| A port and a firewall rule from the Hyper-V machine to the database | vtr's database rows on Hyper-V | 16 |
| More than 8 processors in the Hyper-V runner | Hyper-V on every core | 16, 13g |
| When the suite may have the whole PC | Numbers above 4 threads | 16 |
| The installs on the Linux computer; starting the Linux lead | Its baseline and traces | 16 |
| A look at the website, another browser, a phone, a printer | Those checks of the site and the printer finder | 12q, 12m, 12l |
| Putting the theme studio online | The studio for everybody | 12o |
| What people should build with the framework | A second example that is real, not guessed | 12i |
| Listening to Contour; its first installation; measuring their ZO | Its sound settled, and a release | 13d, 20 |
| A Windows virtual machine, a firewall rule for tests, a second Hyper-V host | Power cuts, old Windows, live migration, tagged frames | 22, 13g |
| `mac80211_hwsim` loaded once as root | The Wi-Fi test against `hostapd` | 25 |
| Approvals: proposed decision records, deleting merged branches | A settled record, a smaller tree | 13h |
| A maker's guide behind an account; ordering the HAT | The receiver's update; the HAT itself | 13e, 27 |
| A review of the security code by somebody outside | A claim that it is ready for production | 12b |
| The boards: a Pi 3B first | M14 | 15 to 15h |
| Accounts at AWS and Azure | M15 | 14 |

## Milestones

In this order (the owner's request of 2026-12-28, arranged by the lead); each open phase
belongs to one. `tools/plan.py left --milestone M6` lists what one has left.

| Milestone | Reached when | Phase |
|---|---|---|
| **M6: The first performance loop** | The suite runs each row for an hour without a crash; each computer that takes part has a baseline and traces; the owner has pictures of where the time goes and a report of what became faster; the notes are a skill that a fresh session has used | 12r, 16 |
| M7: Raspberry Pi 3B, emulated | hello-web's image and every part of the board run on QEMU or a model; what only a board can show is listed | 25 |
| M8: KVM and Hyper-V | Images as good as a Linux server on the same machine: every core, disks, a console, long runs, with numbers beside Linux and Windows | 13g |
| M8b: Clusters | A service of three nodes loses any one, its leader included, under load, goes on and gives no wrong answer, written by somebody new to it; members on Linux, Windows, KVM and Hyper-V in one cluster | 29 |
| M9: The framework | One source for a service on every host, proved by a second application; hello-web on Windows | 12i, 18, 22 |
| M10: Foundations | One style of errors, the heap, shared drivers, the transactional store; then a second performance loop | 13j, 13i, 13f, 12e, 12k, 12j, 17 |
| M11: Guides, APIs, website | Every library has a guide and an API fit to ship | 12l, 12m, 19, 23, 20, 21, 24, 12o, 12q |
| M12: Encrypted DNS | hello-web asks for names in secret and shows it | 11d |
| M13: All other software | Every remaining library, and every driver that can be written without its board or cloud | 11c, 11e, 12b, 12c, 12d, 12f, 12p, 13, 13c, 13d, 13e, 13h, 26, 28 |
| M14: Real boards | Each board's image runs to its last step, the Raspberry Pi 3B first | 15d, 15, 15b, 15c, 15e, 15f, 15g, 15h, 27 |
| M15: Clouds | The images run on AWS and Azure | 14 |

M1 to M5 are declared ([their definitions](plan/milestones.md#m1-definition)). A milestone
is declared by Claude after `tools/ci.sh status last-line` passes on its tree.

**Nothing before M14 needs a board, an account or an act of the owner** (the owner,
2026-12-28: "the real board will need to wait; I need to make sure you don't block the
project on M7 not being complete. real hardware should be moved to a later milestone.").
When only a board can settle a question, the item says what it assumes, and 15 to 15h have
the check.

## Status

| Phase | Deliverable | Needs | Status |
|---|---|---|---|
| [12r](plan/phase-12r-benchmark-suite.md) | The benchmark suite: vtr, Tokio and ASP.NET Core | Windows, Linux, Hyper-V | In progress |
| [16](plan/phase-16-performance-loop.md) | The loop: baseline, traces, buckets, optimizing, reports, a skill | Windows, Linux, Hyper-V | In progress |
| [25](plan/phase-25-pi-3b-emulated.md) | The Raspberry Pi 3B on QEMU and models | QEMU | In progress |
| [13g](plan/phase-13g-virtual-machines.md) | KVM and Hyper-V | QEMU, Hyper-V | In progress |
| [29](plan/phase-29-clusters.md) | Clusters: members and a leader, executors with an address, objects that are kept, REST for both | Linux, Windows, QEMU, Hyper-V | Not started |
| [12i](plan/phase-12i-application-framework.md) | The application framework, with the collector as its second example | Host, QEMU | In progress |
| [18](plan/phase-18-hello-web-edges.md) | hello-web's edges and security diagnostics | Host, QEMU | In progress |
| [22](plan/phase-22-windows.md) | Windows: IOCP, Registered I/O, I/O rings, a web host | Windows | In progress |
| [13j](plan/phase-13j-exceptions.md) | vtr designed around exceptions, in every build | Host, QEMU | In progress |
| [13i](plan/phase-13i-general-heap.md) | A general heap, with or without an operating system | Host, QEMU | In progress |
| [13f](plan/phase-13f-peripheral-drivers.md) | Shared buses, protocols and drivers that no composition needs | QEMU | In progress |
| [12e](plan/phase-12e-transactional-store.md) | A transactional store | Host, QEMU | Not started |
| [12k](plan/phase-12k-review-speed-findings.md) | Speed: known costs, each ended by its own number | Host, QEMU | In progress |
| [12j](plan/phase-12j-number-formatting.md) | Formats worked out by the compiler, in `charconv` | Host | In progress |
| [17](plan/phase-17-memory-and-size.md) | Memory and code size | Host, QEMU | In progress |
| [12l](plan/phase-12l-usage.md) | A guide and real examples for every library | Host | In progress |
| [12m](plan/phase-12m-apis-from-examples.md) | APIs from their examples: core and I/O, and how it is done | Host, QEMU | In progress |
| [19](plan/phase-19-web-apis.md) | The same for the web stack | Host | In progress |
| [23](plan/phase-23-network-apis.md) | The same for the network stack and its services | Host | In progress |
| [20](plan/phase-20-storage-time-media-apis.md) | The same for storage, time and media | Host | In progress |
| [21](plan/phase-21-bus-and-chip-apis.md) | The same for buses, chips and boards; the boards' pages | QEMU | In progress |
| [24](plan/phase-24-operating-system-apis.md) | The same for the operating systems' backends | Windows, Linux | In progress |
| [12o](plan/phase-12o-theme-studio.md) | The theme studio, in a browser | Browser | In progress |
| [12q](plan/phase-12q-website.md) | The website | Browser | In progress |
| [11d](plan/phase-11d-encrypted-dns.md) | Encrypted DNS | Host, QEMU | In progress |
| [11c](plan/phase-11c-io-backends.md) | Linux epoll as another I/O backend | Host | Not started |
| [11e](plan/phase-11e-http-after-showcase.md) | Pooled connections, WebSockets, BBR | Host | Not started |
| [12b](plan/phase-12b-operability.md) | Operability, hardening, signed updates | Host, QEMU | Not started |
| [12c](plan/phase-12c-local-network.md) | The local link and several interfaces | Host | In progress |
| [12d](plan/phase-12d-application-libraries.md) | `compress`, `json`, `charconv`, `web`: the rest | Host | In progress |
| [12f](plan/phase-12f-proxies.md) | Proxies | Host, QEMU | In progress |
| [12p](plan/phase-12p-dithered-pictures.md) | Dithered pictures | Host | Not started |
| [13](plan/phase-13-precision-time.md) | Precision time: NTP, NTS, PTP | Host, QEMU | In progress |
| [13c](plan/phase-13c-radio.md) | Radio networks, on simulation | Host, QEMU | Not started |
| [13d](plan/phase-13d-audio.md) | Contour, measured, and in Windows' audio path | Windows | In progress |
| [13e](plan/phase-13e-gpsdo-hat.md) | The GPSDO HAT: board design, firmware, twin | Host, QEMU | In progress |
| [13h](plan/phase-13h-workability.md) | A tree that agents can work in | Host | In progress |
| [26](plan/phase-26-boards-emulated.md) | The other boards on QEMU and models | QEMU | In progress |
| [28](plan/phase-28-clouds-emulated.md) | What clouds need, on QEMU | QEMU | In progress |
| [15d](plan/phase-15d-rpi-3b.md) | The Raspberry Pi 3B itself | The board | Not started |
| [15](plan/phase-15-hardware.md) | The method for every board; an x86-64 machine | The board | Not started |
| [15b](plan/phase-15b-rp2350.md) | The RP2350 | The board | Not started |
| [15c](plan/phase-15c-esp32.md) | The ESP32 | The board | Not started |
| [15e](plan/phase-15e-rpi-zero-2w.md) | The Raspberry Pi Zero 2 W | The board | Not started |
| [15f](plan/phase-15f-rpi-4b.md) | The Raspberry Pi 4B | The board | Not started |
| [15g](plan/phase-15g-rpi-5.md) | The Raspberry Pi 5 | The board | Not started |
| [15h](plan/phase-15h-zcu102.md) | A ZynqMP board | The board | Not started |
| [27](plan/phase-27-gpsdo-hat-bench.md) | The GPSDO HAT on the bench | The HAT, a Pi | Not started |
| [14](plan/phase-14-clouds.md) | AWS and Azure instances | Accounts | Not started |

## What's left

<!-- generated by tools/plan.py: do not edit by hand -->
49 phase files open: 789 open, 999 open sub-items, 1703 ticked. Each lists its first 3 open items (a ticked one has open gaps); `tools/plan.py left [PHASE...] [--depth 2]` lists them all.

- [12r](plan/phase-12r-benchmark-suite.md): 32 open, 27 open sub-items, 34 ticked (the first 3 of 34 below)
  - Before any load: (3 open sub-items)
  - Closed loop and open loop (decision 0285 item 3), --connections, --at-once... (11 open sub-items)
  - --server-cpu 50 finds the rate (0285 item 4). (3 open sub-items)
- [16](plan/phase-16-performance-loop.md): 38 open, 22 open sub-items, 1 ticked (the first 3 of 38 below)
  - 1. Fair first.
  - 2. The baseline:
  - 3. Traces of the same rows:
- [25](plan/phase-25-pi-3b-emulated.md): 32 open, 32 open sub-items, 90 ticked (the first 3 of 36 below)
  - GPIO, pin mux and pads: (1 open sub-item)
  - Clocks (CPRMAN, or the mailbox where the firmware owns a clock); power...
  - Thermal sensor, and the firmware's throttling state.
- [13g](plan/phase-13g-virtual-machines.md): 20 open, 21 open sub-items, 82 ticked (the first 3 of 24 below)
  - (ticked) VMBus (decision 0201, hal/hyperv): (1 open sub-item)
  - (ticked) NetVSC with RNDIS, as a packet device, passing the packet-device contract... (1 open sub-item)
  - StorVSC as a block_device, passing the block contract suite against the... (1 open sub-item)
- [29](plan/phase-29-clusters.md): 11 open, 21 open sub-items, 0 ticked (the first 3 of 11 below)
  - 1. The design, before any code: (4 open sub-items)
  - 2. Membership: (3 open sub-items)
  - 3. Agreement and the leader: (4 open sub-items)
- [12i](plan/phase-12i-application-framework.md): 9 open, 20 open sub-items, 9 ticked (the first 3 of 10 below)
  - 3. B1, what is wrong ("B1: fix what is wrong"), each with a test that fails... (3 open sub-items)
  - 4. A1, one composition class with the application in it ("A1: one... (6 open sub-items)
  - 5. B2, what every service needs ("B2: what every service needs"): (9 open sub-items)
- [18](plan/phase-18-hello-web-edges.md): 56 open, 3 open sub-items, 2 ticked (the first 3 of 56 below)
  - Account for the eleven reported skips:
  - Verification held by this assistant in this session only: (2 open sub-items)
  - The additional native HTTP heap-frame ASan late-EOF probe deferred at the...
- [22](plan/phase-22-windows.md): 4 open, 36 open sub-items, 42 ticked (the first 3 of 9 below)
  - (ticked) The Windows toolchain (2026-12-22, decision 0210): (4 open sub-items)
  - (ticked) IOCP (GAP-32; moved here from phase 14; 2026-12-22, decision 0211): (6 open sub-items)
  - (ticked) Windows I/O rings (GAP-34; 2026-12-22, decision 0212): (4 open sub-items)
- [13j](plan/phase-13j-exceptions.md): 10 open, 63 open sub-items, 72 ticked (the first 3 of 15 below)
  - (ticked) E3. The DWARF unwinder (CFI parser and row interpreter, .eh_frame_hdr... (2 open sub-items)
  - (ticked) E4. The personality routine, LSDA parser, __cxa_* layer, per-core pool and... (2 open sub-items)
  - At E9's start, research/exceptions-api-conventions/survey.py moves to a new...
- [13i](plan/phase-13i-general-heap.md): 9 open, 22 open sub-items, 41 ticked (the first 3 of 15 below)
  - No-OS wiring:
  - (ticked) Memory-provider contract: (2 open sub-items)
  - (ticked) The heap: 2 MiB segments aligned to the huge page (smaller, configurable, on... (2 open sub-items)
- [13f](plan/phase-13f-peripheral-drivers.md): 11 open, 30 open sub-items, 59 ticked (the first 3 of 17 below)
  - (ticked) exfat_repair_fuzz and fat_repair_fuzz check that a repair keeps the data... (1 open sub-item)
  - SDMA and ADMA2 in hal/sdhci. (2 open sub-items)
  - USB isochronous transfers (Claude, 2026-12-13: kept).
- [12e](plan/phase-12e-transactional-store.md): 17 open, 3 open sub-items, 0 ticked (the first 3 of 17 below)
  - 1. Decision record (the next free number; - Governs: the new directories):
  - 2. reduce: the concept, the scalar reference with its fixed summation order...
  - 3. txstore skeleton (the new-library layout) with the format:
- [12k](plan/phase-12k-review-speed-findings.md): 42 open, 29 open sub-items, 43 ticked (the first 3 of 46 below)
  - 1. The missing measurements (WR-T1). (2 open sub-items)
  - (ticked) 2. AES-GCM on the CPU's instructions hashes four blocks for each reduction... (2 open sub-items)
  - 4. Large answers from an image. (2 open sub-items)
- [12j](plan/phase-12j-number-formatting.md): 8 open, 7 open sub-items, 3 ticked (the first 3 of 8 below)
  - 1. The full experiment, go or no-go, on a quiet machine under the measure... (6 open sub-items)
  - 2. The integer writer:
  - 3. The formatter for integers and strings, its decision record, and...
- [17](plan/phase-17-memory-and-size.md): 31 open, 51 open sub-items, 92 ticked (the first 3 of 38 below)
  - Pools draw pages on demand (the owner, 2026-12-16; plan/rules.md, "Pools... (39 open sub-items)
  - The router's pull_body frame (216 to 224 bytes) comes from the default pool...
  - A request's arena is one block sized for the worst case any route could need...
- [12l](plan/phase-12l-usage.md): 9 open, 19 open sub-items, 191 ticked (the first 3 of 16 below)
  - First programs that meet something real. (3 open sub-items)
  - (ticked) Batch 0, the machinery: (1 open sub-item)
  - Batch 2, I/O and the runtime's corners: (2 open sub-items)
- [12m](plan/phase-12m-apis-from-examples.md): 23 open, 135 open sub-items, 158 ticked (the first 3 of 34 below)
  - Shared: a finished layer over the protocols, and a user for each layer. (63 open sub-items)
  - net-linux (guide):
  - web-client (guide): (4 open sub-items)
- [19](plan/phase-19-web-apis.md): 8 open, 3 open sub-items, 19 ticked (the first 3 of 9 below)
  - (ticked) json (guide): (1 open sub-item)
  - hpack and qpack on field-coding's writer, or numbers that say not to:
  - web-json (guide): (2 open sub-items)
- [23](plan/phase-23-network-apis.md): 21 open, 32 open sub-items, 79 ticked (the first 3 of 21 below)
  - netstack calls what ip, udp, tcp and ethernet have now, and its own copies go. (7 open sub-items)
  - netstack (guide): (1 open sub-item)
  - ethernet (guide): (1 open sub-item)
- [20](plan/phase-20-storage-time-media-apis.md): 23 open, 45 open sub-items, 182 ticked (the first 3 of 31 below)
  - kept (guide): (3 open sub-items)
  - drive (guide): (11 open sub-items)
  - any-drive (guide): (2 open sub-items)
- [21](plan/phase-21-bus-and-chip-apis.md): 23 open, 53 open sub-items, 126 ticked (the first 3 of 37 below)
  - (ticked) machine (guide): (1 open sub-item)
  - (ticked) regs (guide): (1 open sub-item)
  - (ticked) devicetree (guide): (1 open sub-item)
- [24](plan/phase-24-operating-system-apis.md): 17 open, 16 open sub-items, 37 ticked (the first 3 of 20 below)
  - uring (guide): (1 open sub-item)
  - iocp (guide):
  - rio (guide): a batch is one call, and the engine of a UDP server takes no...
- [12o](plan/phase-12o-theme-studio.md): 6 open, 17 open sub-items, 45 ticked (the first 3 of 6 below)
  - The WebAssembly host layer and preset, with color and theme building and... (3 open sub-items)
  - The studio page (examples/, an application). (11 open sub-items)
  - Tests: (1 open sub-item)
- [12q](plan/phase-12q-website.md): 7 open, 32 open sub-items, 56 ticked (the first 3 of 19 below)
  - (ticked) Quality, checked and not only looked at: (2 open sub-items)
  - Publishing: a GitHub Actions workflow that builds and checks the site and... (5 open sub-items)
  - First, from part 1's self-review: (1 open sub-item)
- [11d](plan/phase-11d-encrypted-dns.md): 5 open, 9 open sub-items, 2 ticked (the first 3 of 6 below)
  - hello-web's resolver on encrypted DNS: (1 open sub-item)
  - (ticked) EDNS(0) (RFC 6891) in dns, beside the TCP fallback, and DNS over TLS (RFC... (5 open sub-items)
  - DNS over HTTPS (RFC 8484) on the HTTP/2 client, and DNS over QUIC (RFC 9250)...
- [11c](plan/phase-11c-io-backends.md): 1 open, 0 open sub-items, 0 ticked
  - A Linux epoll backend, passing the same contract suites, with a benchmark...
- [11e](plan/phase-11e-http-after-showcase.md): 6 open, 5 open sub-items, 0 ticked (the first 3 of 6 below)
  - Protocol negotiation and pooled connections across versions, with per-core... (3 open sub-items)
  - BBR-family congestion control, WebSockets; WebTransport as standards mature. (1 open sub-item)
  - External test evidence (plan/rules.md, GAP-35 to GAP-37), each landing with...
- [12b](plan/phase-12b-operability.md): 10 open, 10 open sub-items, 0 ticked (the first 3 of 10 below)
  - Production operability: (10 open sub-items)
  - telemetry histograms and tracing (architecture sections 5 and 12; GAP-7).
  - Slow-sender and connection-exhaustion defence (scheduled by the owner...
- [12c](plan/phase-12c-local-network.md): 11 open, 29 open sub-items, 8 ticked (the first 3 of 11 below)
  - Zero configuration on the local link (GAP-11, GAP-12, GAP-14). (8 open sub-items)
  - More than one interface (GAP-13): (1 open sub-item)
  - AF_XDP as a packet device in hal/linux (GAP-7).
- [12d](plan/phase-12d-application-libraries.md): 5 open, 38 open sub-items, 73 ticked (the first 3 of 6 below)
  - compress: inflate first (a client must accept what servers send), deflate...
  - (ticked) json: a streaming reader and writer that don't allocate (RFC 8259), useful... (1 open sub-item)
  - charconv (the owner, 2026-12-15): (7 open sub-items)
- [12f](plan/phase-12f-proxies.md): 12 open, 0 open sub-items, 1 ticked (the first 3 of 12 below)
  - The direct factories on the concept:
  - SOCKS5 client as a factory over an inner factory (RFC 1928; username and...
  - SOCKS4 and SOCKS4a clients and servers (the owner, 2026-12-14; decision 0106...
- [12p](plan/phase-12p-dithered-pictures.md): 8 open, 15 open sub-items, 0 ticked (the first 3 of 8 below)
  - 1. The experiment, thrown away afterwards; its numbers go into item 3's record. (6 open sub-items)
  - 2. The score, as a test tool that both libraries use:
  - 3. The decision record:
- [13](plan/phase-13-precision-time.md): 8 open, 13 open sub-items, 29 ticked (the first 3 of 10 below)
  - (ticked) A full NTP client: (2 open sub-items)
  - The review of phase 13 (plan/reviews/2026-12-11-p13-time.md, 2026-12-11; 15...
  - Interleaved mode ("xleave", draft-ietf-ntp-interleaved-modes): (1 open sub-item)
- [13c](plan/phase-13c-radio.md): 9 open, 12 open sub-items, 0 ticked (the first 3 of 9 below)
  - A decision record for the new library area (radio, or another name), as...
  - Foundations (GAP-21): (4 open sub-items)
  - MeshCore (GAP-25):
- [13d](plan/phase-13d-audio.md): 43 open, 36 open sub-items, 45 ticked (the first 3 of 45 below)
  - Compare the supplied bass preset (120 Hz band, 20 ms detection, 5 ms relief...
  - Prepare the comparative listening of the feedforward dynamic band and onset...
  - Bass dynamics (decision 0085) to implemented:
- [13e](plan/phase-13e-gpsdo-hat.md): 37 open, 3 open sub-items, 3 ticked (the first 3 of 39 below)
  - Merge ghat-outputs (L6; last commit b95a21ac; worktree...
  - No HAT component has had its fresh-session adversarial review.
  - (ticked) Benchmarks on a quiet machine: (2 open sub-items)
- [13h](plan/phase-13h-workability.md): 38 open, 66 open sub-items, 65 ticked (the first 3 of 47 below)
  - Approvals (from 13h's "Approvals"): (3 open sub-items)
  - (ticked) D21: re-point the sixteen rfc9293.md rows that cite next_output. (1 open sub-item)
  - (ticked) C14: the decision template's "Governs:" line, backfilled by script; numbered... (3 open sub-items)
- [26](plan/phase-26-boards-emulated.md): 20 open, 21 open sub-items, 13 ticked (the first 3 of 26 below)
  - From 13k's item 16 (5, RP1:, moved 2026-12-14; PIO stays in 13k):
  - (ticked) RP1 endpoint layer, against a simulated RP1 on the simulated PCIe bus... (4 open sub-items)
  - (ticked) RP1 GPIO, pin mux and pads. (4 open sub-items)
- [28](plan/phase-28-clouds-emulated.md): 11 open, 0 open sub-items, 1 ticked (the first 3 of 11 below)
  - Open items of decision 0036, carried from phase 8 (the Arm cloud hosts of...
  - ENA (AWS): the admin and I/O queues and LLQ, against a model built from...
  - Hyper-V vPCI (hv_pci):
- [15d](plan/phase-15d-rpi-3b.md): 40 open, 3 open sub-items, 0 ticked (the first 3 of 40 below)
  - The bring-up image on the 3B, to its last step.
  - The compositions and contract suites on the 3B, and the DMA...
  - Cycle and latency costs on the 3B, with 13k item 4's harness (phase 15's list).
- [15](plan/phase-15-hardware.md): 8 open, 0 open sub-items, 0 ticked (the first 3 of 8 below)
  - The bring-up image on an x86-64 machine, to its last step.
  - The compositions and contract suites on the machine, and the DMA...
  - Cycle and latency costs on the machine, with 13k item 4's harness (the list...
- [15b](plan/phase-15b-rp2350.md): 7 open, 0 open sub-items, 0 ticked (the first 3 of 7 below)
  - The bring-up image on the RP2350, to its last step.
  - The compositions and contract suites on the RP2350, and the DMA...
  - Cycle and latency costs on the RP2350, with 13k item 4's harness (phase 15's...
- [15c](plan/phase-15c-esp32.md): 4 open, 0 open sub-items, 0 ticked (the first 3 of 4 below)
  - The bring-up image on the ESP32, to its last step.
  - The compositions and contract suites on the ESP32, and the DMA...
  - Cycle and latency costs on the ESP32, with 13k item 4's harness (phase 15's...
- [15e](plan/phase-15e-rpi-zero-2w.md): 8 open, 0 open sub-items, 0 ticked (the first 3 of 8 below)
  - The bring-up image on the Zero 2 W, to its last step.
  - The compositions and contract suites on the Zero 2 W, and the DMA...
  - Cycle and latency costs on the Zero 2 W, with 13k item 4's harness (phase...
- [15f](plan/phase-15f-rpi-4b.md): 9 open, 0 open sub-items, 0 ticked (the first 3 of 9 below)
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
- [27](plan/phase-27-gpsdo-hat-bench.md): 2 open, 0 open sub-items, 0 ticked
  - The GPSDO HAT (phase 13e):
  - Precision time on real boards (phases 13 and 13k item 6):
- [14](plan/phase-14-clouds.md): 6 open, 0 open sub-items, 0 ticked (the first 3 of 6 below)
  - AWS: the image (above) boots on an instance with ENA and NVMe, x86-64 and...
  - Azure: the image (above) boots with VMBus, NetVSC and MANA (accelerated...
  - Verify the multiple-interface support (phase 12c) on an instance with two NICs.
<!-- end generated -->
