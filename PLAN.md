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
for anything, M7 and M8 go on. After the suite: Hyper-V on all cores evenly, then the
[flush levels](plan/adhoc/phase-16-details.md) (the owner, 2026-12-31).

## What waits for the owner

None of it holds up a milestone: until it is answered, a page says "not measured" and the
work goes on. The items are in each phase's "The owner's part".

| What | Unlocks | Phase |
|---|---|---|
| More than 8 processors in the Hyper-V runner | Hyper-V on every core | 16, 13g |
| When the suite may have the whole PC | Numbers above 4 threads | 16 |
| A look at the website, another browser, a phone, a printer | Those checks of the site and the printer finder | 12q, 12m, 12l |
| Putting the theme studio online | The studio for everybody | 12o |
| What people should build with the framework | A second example that is real, not guessed | 12i |
| Listening to Contour; its first installation; measuring their ZO | Its sound settled, and a release | 13d, 31 |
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
| M11: Guides, APIs, website | Every library has a guide and an API fit to ship | 12l, 12m, 30, 19, 23, 20, 31, 21, 24, 12o, 12q |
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
| [12m](plan/phase-12m-apis-from-examples.md) | APIs from their examples: how it is done, and what is shared | Host, QEMU | In progress |
| [30](plan/phase-30-core-io-apis.md) | The same for core and I/O | Host, QEMU | In progress |
| [19](plan/phase-19-web-apis.md) | The same for the web stack | Host | In progress |
| [23](plan/phase-23-network-apis.md) | The same for the network stack and its services | Host | In progress |
| [20](plan/phase-20-storage-time-media-apis.md) | The same for storage and time | Host | In progress |
| [31](plan/phase-31-media-apis.md) | The same for sound and pictures | Host | In progress |
| [21](plan/phase-21-bus-and-chip-apis.md) | The same for buses, chips and boards; the boards' pages | QEMU | In progress |
| [24](plan/phase-24-operating-system-apis.md) | The same for the operating systems' backends | Windows, Linux | In progress |
| [12o](plan/phase-12o-theme-studio.md) | The theme studio, in a browser | Browser | In progress |
| [12q](plan/phase-12q-website.md) | The website | Browser | In progress |
| [11d](plan/phase-11d-encrypted-dns.md) | Encrypted DNS | Host, QEMU | In progress |
| [11c](plan/phase-11c-io-backends.md) | Linux epoll as another I/O backend | Host | Not started |
| [11e](plan/phase-11e-http-after-showcase.md) | Pooled connections, WebSockets, BBR | Host | In progress |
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
51 phase files open: 804 open, 1147 open sub-items, 1333 ticked. Below: open items + open sub-items. The first items are those of M6; `tools/plan.py left [PHASE...] [--depth 2]` lists them all.

- 12r: 27 + 92
  - Every server, way and call works once: (19 open sub-items)
  - (ticked) Placement and the stop ("What a run takes of the computer", 0285 item 12)... (1 open sub-item)
  - Closed loop and open loop (decision 0285 item 3), --connections, --at-once... (13 open sub-items)
  - and 31 more
- 16: 49 + 80
  - 1. Fair first. (26 open sub-items)
  - 2. The baseline: (2 open sub-items)
  - 3. Traces of the same rows:
  - and 47 more
- 25: 32 + 32
- 13g: 27 + 21
- 29: 12 + 30
- 12i: 9 + 23
- 18: 56 + 4
- 22: 4 + 36
- 13j: 10 + 63
- 13i: 10 + 23
- 13f: 11 + 30
- 12e: 17 + 3
- 12k: 41 + 29
- 12j: 8 + 7
- 17: 31 + 51
- 12l: 9 + 19
- 12m: 13 + 79
- 30: 10 + 59
- 19: 8 + 3
- 23: 22 + 36
- 20: 14 + 38
- 31: 9 + 7
- 21: 23 + 53
- 24: 17 + 16
- 12o: 6 + 17
- 12q: 7 + 32
- 11d: 5 + 9
- 11c: 1 + 0
- 11e: 7 + 5
- 12b: 10 + 10
- 12c: 10 + 29
- 12d: 6 + 42
- 12f: 12 + 0
- 12p: 8 + 15
- 13: 8 + 13
- 13c: 9 + 12
- 13d: 43 + 36
- 13e: 37 + 3
- 13h: 36 + 66
- 26: 20 + 21
- 28: 11 + 0
- 15d: 40 + 3
- 15: 9 + 0
- 15b: 7 + 0
- 15c: 4 + 0
- 15e: 8 + 0
- 15f: 9 + 0
- 15g: 10 + 0
- 15h: 4 + 0
- 27: 2 + 0
- 14: 6 + 0
<!-- end generated -->
