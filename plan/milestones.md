# Milestone definitions

## The milestones from M6 on (2026-12-28)

`PLAN.md`'s milestone table has the order, each one's "reached when" and its phases. The
order comes from the owner's request of 2026-12-28 (`plan/briefs/benchmarking-round.md`):
M6 is the performance loop, and M7 and beyond prioritize the Raspberry Pi 3B, KVM and
Hyper-V. The rest was arranged by the lead (Claude), after a reviewer's verdict:

- **M7 needs no board.** The owner, 2026-12-28, on the draft's "M7: Raspberry Pi 3B ...
  first, then on a real board": "the real board will need to wait; I need to make sure you
  don't block the project on M7 not being complete. real hardware should be moved to a
  later milestone." Claude's reading: M7 is reached on QEMU and register models alone;
  every real board is in M14; no milestone before that needs a board, an account or an act
  of the owner. What waits for the owner is one list in `PLAN.md`, and an unanswered line
  leaves a row "not measured".
- **M8b, clusters,** is the owner's request of 2026-12-28 (their words are in
  [phase 29](phase-29-clusters.md)): "This comes after M8". Claude's reading: directly
  after it, before the framework; the letter keeps the later numbers as they are.
- **M10, the foundations, comes before the guides (M11),** so that no guide is written for
  error handling that then changes, and before any hardware, as the owner wanted it on
  2026-12-13 (the heap, exceptions, the transactional store).
- **M13 orders the other boards' drivers by their own worth,** not by a board's day.
- **M14 starts with the Pi 3B.** Its phases write no new drivers (the owner, 2026-12-13).
- Known costs that no trace of M6 asks for wait for M10's second loop.

These orders of the owner gave way to the request of 2026-12-28: one milestone for each
board with x86-64 first, Hyper-V after all Pi drivers, and M6 as every known cost of
hello-web (2026-12-17); the framework right after M5, before M6 (2026-12-23); the security
diagnostics in M6 (2026-12-19), now in M9. Text written before that day uses the old
numbers: [plan/done/](done/README.md#the-milestones-old-numbers) has both.

## M1 definition

One application source that:

1. Obtains its IPv4 address, netmask and gateway with DHCPv4, and renews the lease.
2. Answers mDNS queries for its `<hostname>.local` name with its address.
3. Runs an HTTP/1.1 server whose response contains a fixed greeting and a timer value read
   at request time (uptime from the monotonic clock), so successive responses differ.

built, without changes to the application logic, as three compositions:

| Composition | I/O underneath | DHCPv4 | mDNS | HTTP |
|---|---|---|---|---|
| **No OS**: bootable image on QEMU | VirtIO-net, native TCP/IP stack | Native client | Native UDP | Native TCP |
| **Linux**: ordinary process | io_uring on kernel sockets | Not applicable; the OS owns the address | io_uring UDP socket | io_uring TCP socket |
| **Linux, native stack**: ordinary process | io_uring on a TAP device, native TCP/IP stack | Native client | Native UDP | Native TCP |

The first two are the product: the same libraries with and without an operating system. The
third is the development vehicle: it runs the entire no-OS network path, DHCP included, as a
Linux process under sanitizers and a debugger, and differs from the bootable image only in
the packet device and the platform beneath it.

M1 is reached when an automated test, run in CI with no hardware, starts each composition,
resolves the name over mDNS from outside it, issues two HTTP requests, and checks the
greeting and that the timer value advanced; and when the footprint tooling confirms that the
Linux sockets build links no native TCP/IP, driver or platform code and the bootable image
links no io_uring code. The application is written as ordinary coroutine code against the
libraries; DHCP, mDNS and HTTP run as concurrent tasks on the executor.

Out of scope for M1: IPv6, TLS, DNS-SD service advertisement, multicore, a second
architecture, HTTP client, storage, advanced io_uring features beyond what the three
compositions need.

## The milestones after M4 (the owner, 2026-12-17)

*M6 and later were replaced on 2026-12-28 (above); the numbers here are the old ones.*

The owner replaced M5 to M7 (everything but hardware and clouds, then hardware, then the
clouds) with milestones in this order; the earlier definitions follow, kept for the
record. A milestone takes items from any phase: the phase files keep the work, and each
definition below names what it takes. Work no milestone names belongs to M18, ahead of
the clouds; an item a milestone needs moves into that milestone (by dependency, the owner,
2026-12-17).

The phase files follow these definitions (2026-12-17, at the owner's request to review
the phases for cohesion): each open phase belongs to one milestone, and `PLAN.md`'s
milestone table names its phases, so `tools/plan.py left --milestone MN` lists exactly
that milestone's work. The definitions below say where the items came from; the table
says where they are now. Where the two differ:
- M5's items from 12d (server-sent events) and 13j (T1, T2, T3, T6 and T9) are in 12g,
  in "What hello-web needs from other phases"; the stability statistics the dashboard
  shows have landed, so M5 takes no open item of phase 13.
- M5b is phase 12i, added 2026-12-23.
- M5c is phases 12l, 12m and 12n, added 2026-12-23, 12o, added 2026-12-24, and
  12q, added 2026-12-25.
- M6 is phase 12h, which holds the cost, pool and benchmark items named below, the
  showcase's numbers, and the security-related diagnostics moved by the owner on
  2026-12-19 for another agent, including the current HTTPS investigation; and phase 12j,
  the compile-time formats (the owner, 2026-12-23); and phase 12k, speed from the
  whole-repository review (the owner, 2026-12-23, taking the lead's recommendation, with
  its file-system item in 13f for M8).
- M7 is phase 11d.
- M8 keeps 13k whole but its x86-64 item (NUMA), which went to M10.
- M9 is 13g (Hyper-V, and since 2026-12-17 the Windows backends and the owner's Windows
  machine); 13g's clouds section went to phase 14.
- M10 to M16 are phases 15 to 15g, one per target; M17 is 13e, which took the HAT's
  bring-up from phase 15 and the precision-time items it needs from phase 13 (PPS, GNSS,
  the disciplining twin, the stability statistics' open items).
- M18 also holds 11e (phase 11's pool, WebSockets and BBR), 15h, a ZynqMP board's
  bring-up, which no hardware milestone names, and 12p, dithered pictures (added
  2026-12-24, placed by the lead).
- M19 is phase 14, in two parts: on QEMU, then on instances.

- **M5: the hello-web showcase.** Phase 12g's hello-web item, every part, closed by part
  (i), the live dashboard page; its error-page items; the Linux host's ctest; and what
  those need from other phases: 11's HTTP/3 and the QUIC it rests on, 11b's prototype,
  verdict and the contract's adoption (before HTTP/3, the owner, 2026-12-17) and its IPv6
  on the hosted sockets, 12d's server-sent events and the `web` items hello.cpp uses,
  13j's T1, T2, T3, T6 and T9, and the clock-stability statistics (13,
  `libraries/time/stability/`) the dashboard shows. Reached when hello-web serves the
  dashboard on every host it builds for, its tests pass on the outer tier, and
  `tools/ci.sh status last-line` passes (that run also stands for M4's).

  Declared by Claude on 2026-12-28: phases 11 and 11b closed 2026-12-27 and 12g
  2026-12-28, hello-web serves the dashboard on every host it builds for, the outer tier
  passed at the tree, and the complete last-line run
  `20261228-082157-3346587-15ead4` (3585 s of 3600) passed every stage at it; that run
  also stands for M4's. Its shares left units in tidy, linux-asan, linux-clang,
  interop-runner, the fuzz build, release and packages and a few QEMU and aarch64
  groups, which later completed runs at the tree cover in the ledgers; with the four
  CI-tool fixes those runs needed (stat cache after a build, manifest rewrite, unbuilt
  tidy units' include directories, QEMU output read by position) and two fuzz findings
  (an overflowing LSDA displacement, a TLS 1.2 ClientHello's short extensions block),
  `tools/ci.sh status last-line` passed at the 2026-12-28 tree on which the lead covered
  it. The PC lead's queued merges landed on main after that tree.
- **M5b: the application framework** (added 2026-12-23: the owner chose "All right
  after M5" among the placements of `plan/adhoc/app-host-proposal.md` put to them: B1
  and A1 in M6 with the rest after M7, the same named M7b, all in M18, or all as one
  milestone after M5, before M6). Phase 12i: A1 (one composition class with application
  services and settings), B1 (the framework's defects), B2 (filters, errors, streamed
  responses, an outgoing client, stopping, testing), A2 (the clock in `ntp`) and A3
  (`vtr::app` below `web`), proved by a second example, the collector. Reached when
  phase 12i's "Reached when" holds. Claude's reading: M6 then measures the framework's
  final shape, and 13g's Windows web host builds on its set class.
- **M5c: usage and APIs** (added 2026-12-23, the owner: "for every library in vtr, add
  usage documentation, examples, etc. for how it should be used in real-world", with
  "beautiful exciting UX with a confident flexibility and feature set", and the libraries
  short of shippable improved "from the perspetive of a shippable highly concise and
  understandable example"). Phases 12l (guides, examples, grades) and 12m (the APIs of
  those graded informed demo), and 12n (board support pages, the owner's: "for every
  supported 'board' like a pi3b it should list all the components it uses in a table,
  along with a simple indication of support level"; placed here by the lead), and 12o
  (the theme studio, the owner's: "a theming website ... running the actual vtr color
  code client-side"; placed here by the lead, 2026-12-24), and 12q (the website, the
  owner's: "a Github Pages website. it is a showcase of vtr"; placed here by the lead,
  2026-12-25). Reached when the five phases' "Reached when" holds. Claude's reading: placed by the lead after M5b
  and before M6, so M6 measures the reshaped APIs; the alternatives were M18 or beside M6.
- **M6: hello-web performance and security diagnostics.** hello-web and every library
  on its path made as fast and as small as the design allows, measured: 12g's open
  cost and pool items (the
  frame-refusal fix included), 12d's routing speed, buffer rings and multishot receive on
  the stream contract (adopted in M5, before HTTP/3), 11's benchmarks and single-protocol
  footprint checks, and the showcase's numbers (requests per second per HTTP version,
  latency, image size, memory at idle and under load) recorded on each host, and
  TechEmpower's benchmarks (the owner, 2026-12-25; phase 12h), and the benchmark suite (the
  owner's request of 2026-12-28, phase 12r: a load tool and one REST application on vtr,
  Tokio and ASP.NET Core; placed here by the lead). Reached when every open cost
  item on the path is closed or its gap is accepted by the owner.
  The owner also assigned security-related diagnostics to M6 for another agent on
  2026-12-19; their carried items remain open in phase 12h. The intermittent host HTTPS
  handshake failures moved back into M5 on 2026-12-21 (the owner; phase 12g, "M5
  validation").
- **M7: encrypted DNS in hello-web.** 11's EDNS(0), DNS over TLS, DNS over HTTPS and DNS
  over QUIC, used by hello-web's resolver (NTP server names among them) and shown on its
  dashboard.
- **M8: the Raspberry Pi drivers, on QEMU and register models.** 13f (BCM2837 on
  `raspi3b`, the portable buses, PCIe, xHCI, SDIO, RP1, RP2350) and 13k's Raspberry Pi,
  every-board and microcontroller sections, as far as QEMU and models reach; each
  model's unconfirmed points listed under "To verify on hardware". First, so no driver
  is written twice: 13j's remaining items (the tree exception-first) and 13i, the heap.
- **M9: Hyper-V and Windows.** 13g's Hyper-V section on QEMU, 11c's Windows toolchain,
  IOCP, Registered I/O and I/O rings, then the `hyperv-x86_64` composition on the
  owner's Windows machine and the Windows VM runs (phase 15's items for them).
- **M10 to M17: one milestone per hardware target**, each that target's bring-up from
  phase 15 (its image to the last step, its contract suites on the part, its "To verify
  on hardware" lists walked) with that target's 13k preparation:
  - M10: x86-64 bare metal (a real Intel NIC, the 6c platform checks, NUMA on a large
    server);
  - M11: the RP2350 (both core types);
  - M12: the ESP32;
  - M13: the Raspberry Pi 3B; M14: the Zero 2 W; M15: the 4B; M16: the 5 (each with its
    firmware entry, Wi-Fi and Bluetooth, and multimedia last);
  - M17: the GPSDO HAT, with phase 13's precision time and 13e's board and firmware
    before it.
  The order of M10 to M17 is the owner's to change; each needs the owner's hardware.
- **M18: the rest of the libraries**, ahead of the clouds: what no earlier milestone
  takes (11's other items, 11c's epoll, 12b, 12c, 12d's rest, 12e, 12f, 13's rest, 13c,
  13d, 13h), each placed by what depends on it.
- **M19: cloud VM service images.** 13g's clouds section on QEMU, then phase 14 on AWS
  and Azure with the owner's accounts: the images, their metadata and network
  configuration, the two-NIC instance, and the measurements that need a cloud host's
  NIC.

## M5 definition (replaced 2026-12-17)

Everything but hardware and clouds: every phase except 14 and 15, so that hardware
bring-up (M6) and the clouds (M7) are milestones of their own and start from a finished
library. The owner folded M5b into M5 on 2026-12-13; before that, M5 was boards on
emulation (13b and 13f) alone. M5 is reached when all of these hold:

1. **The M1 application on the boards QEMU models.** It runs in CI on QEMU `raspi3b` (as
   the Raspberry Pi 3B and Zero 2 W compositions), on `xlnx-zcu102` over GIC-400 and
   Cadence GEM, and on `q35` over `e1000e` and `igb`, each composition with its
   simulated twin and its footprint gate. Every driver in phases 13b and 13f passes its
   contract suite against QEMU or, for a Raspberry Pi device QEMU does not model,
   against a register model.
2. **Every phase but 14 and 15 is done.** That covers:
   - 10 and 11 to 11c;
   - 12 to 12g (12g, the hello-web showcase, added 2026-12-14);
   - 13 and 13b to 13k.

   Each is done under [rules.md](rules.md#what-implemented-means) and has had its
   `adversarial-review`.
3. **The code is as done as it can be without hardware.** Every driver, composition,
   bring-up image and test that phases 14 and 15 will run already exists and passes on
   QEMU or against a model (13g and 13k). Each model's unconfirmed assumptions are listed
   in its component's README under "To verify on hardware".

   Only the part of an item that cannot be done here moves out, and the code stays:
   - to phase 15 if it needs a board, a unit, a calibrated capture or other physical
     equipment. Examples: running the drivers on boards, 13d's ZO-fidelity
     measurements, and ordering and populating 13e's HAT.
   - to phase 14 if it needs a cloud instance.

   - to phase 15 (M6, "The owner's items") if it needs the owner (the owner,
     2026-12-13). Examples: the runs in 11c's Windows VM, 13d's listening, loading
     `mac80211_hwsim`, and 13h's approvals.
4. **The tree is exception-first** (phase 13j) and the no-OS heap is in (13i), so phases
   14 and 15 write no code in a style about to change.
5. **Declared by Claude** (the owner's direction of 2026-12-08), after
   `tools/ci.sh status last-line` shows everything passed on the tree that closes the
   last phase. That run also stands for M4's (the owner, 2026-12-13).

## M6 definition (replaced 2026-12-17)

Hardware bring-up ([phase 15](phase-15-hardware.md)). The owner's definition
(2026-12-13): "the code is as done as it can possibly be. Now we're turning subsystems on
one by one on real hardware until they're all tested." M6 writes no new drivers or
features. Each board's bring-up image turns its subsystems on in order; the contract
suites run on the board as the third backend; and each README's "To verify on hardware"
list is walked. What the hardware shows is fixed (the model first, then the driver) with
a test that fails without the fix.

It covers:
- Hyper-V, on the owner's Windows machine. Its Linux counterpart, KVM, already runs in
  CI.
- x86-64 bare metal.
- The microcontrollers.
- The Raspberry Pi boards.
- The GPSDO HAT.
- The items that need the owner (the owner, 2026-12-13): approvals, the Windows VM runs,
  listening, and root on the development machine.

M6 is reached when every item in phase 15 is checked. Phase 15 starts only after M5 is
declared, and does not wait for M7.

## M7 definition (replaced 2026-12-17)

Cloud bring-up ([phase 14](phase-14-clouds.md)), with the owner's cloud accounts. It
follows M6's rule: the code is written and tested in 13g, and M7 turns it on and tests it
on real instances. M7 is reached when:
- the application runs on AWS (ENA, NVMe) and Azure (VMBus, MANA), each with its image
  format, metadata and network configuration;
- the multiple-interface support is verified on a two-NIC instance;
- the measurements that need a cloud host's NIC are taken, and what they show is
  adopted where it pays: `uring` busy polling, zero-copy sends and the `multicore-http`
  profile.

Phase 14 starts after M5 is declared, independently of M6. Like M6, M7 is reached item
by item.

## M4 definition

HTTPS ([phase 10](done/phase-10-tls-m4.md)). M4 is reached when all of these hold:

1. **The M1 application over TLS 1.3, in every composition.** The same `app.hpp` serves
   HTTP on port 80 and HTTPS on port 443 at once, from the same handler, with the
   project's own TLS stack (`tls`, `tls-stream`, `x509`, `crypto`), in a TLS build of
   each composition: Linux io_uring (`web_app_linux_tls`), Linux native stack over TAP
   (`web_app_tap_tls`), the x86-64 UEFI image on QEMU (`web_app_uefi_tls`), and the
   simulated twin (`m1_sim_https`). The plaintext builds stay as they were.
2. **One connection budget, no starvation.** Both listeners share the 32 connections
   the plaintext builds serve; each is guaranteed 8 of them, so a flood on one port
   holds at most 24 and the other port is still served (`connection_budget`,
   `examples/web-app/README.md`).
3. **Credentials and secrets from configuration.** The certificate chain and key have no
   default (`https_config`, `tls_credentials`: a composition that leaves them out does
   not compile); the Linux builds read them from files, the image from the header
   `VTR_WEB_APP_TLS_CREDENTIALS` names (without one, configuring the shipped image fails
   unless throwaway credentials are asked for by name with
   `VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS`; review M4RR-4). The DRBG is instantiated from the platform
   entropy source (RDSEED/RDRAND on bare metal, getrandom on Linux, the seed in the
   simulator).
4. **Tested from outside, in each composition.** An automated test with no hardware
   starts each TLS composition in a network namespace, resolves `vtr.local` over mDNS
   (the native and UEFI compositions take their address over DHCP), fetches the greeting
   twice with curl over HTTP and over HTTPS (TLS 1.3, the chain verified for
   `vtr.local`) and checks that the uptime advanced, runs 8 HTTP and 8 HTTPS curls at
   once, and floods each port with 30 silent connections while fetching from the other
   (`m1_linux_sockets_https`, `m1_linux_tap_https`, `m1_uefi_https`, the image also
   across a link flap). The twin runs 1,000 HTTP and 40 HTTPS clients through the link
   fault matrix with fixed seeds (`m1_sim_https` and `m1_sim_https_<row>`, one test per
   row), and a flood of each port in turn beside 200 HTTP and 40 HTTPS clients
   (`m1_sim_https_budget`).
5. **Pay-for-use.** The footprint gates confirm that the plaintext builds link no TLS,
   X.509, cryptographic primitive (`vtr::crypto::`), DRBG or HTTPS composition code (`m1_footprint_linux`, `_tap`, `_uefi` and the
   Intel and test images), and positive controls that the TLS builds link the TLS
   server, the stream adapter and the DRBG and no TLS client (`m1_footprint_linux_tls`,
   `_tap_tls`, `_uefi_tls`). The TLS memory per connection and its total in the image
   are stated in the web-app README.
6. **Implemented means [rules.md](rules.md#what-implemented-means)**, and the
   `adversarial-review` skill has been run in fresh sessions over what phase 10 added
   (crypto, X.509, TLS, the stream adapter and the HTTPS compositions); its findings are
   fixed with failing-first tests or carried to the next phase.
7. **Declared by Claude** (the owner's direction of 2026-12-08), after the last line
   passes (`tools/ci.sh status last-line`; `tools/ci.sh all`, named here before, was
   retired on 2026-12-12). The owner moved that run to before M5 (below).

Evidence so far (2026-12-11, linux-gcc and kvm-x86_64, a machine at load 30 to 100):
`m1_linux_sockets_https`, `m1_linux_tap_https` and `m1_uefi_https` pass (on the image
each flood peaked at 24 connections and was refused past it, 11 handshakes, the address
kept and HTTPS served again across the link flap); `m1_sim_https` passes every row of
the matrix (1,000 HTTP and 40 HTTPS clients all served, 123 handshakes per row, none
failed, no frame fallback); `m1_sim_https_budget` passes (443 flooded: 24 held, 2,492
plain sessions served, none failed; 80 flooded: 24 held, 97 HTTPS sessions served, none
failed), and fails with the reserve removed from the budget rule (`tools/mutate.py`).
The plaintext and TLS footprint gates pass. The x86-64 image grows from 307,200 to
574,464 bytes of PE image and by 3.4 MB of `.bss` (24 TLS slots of 40,992 bytes, 16 more
TCP connections). Not run: the AArch64 TLS image (`qemu-aarch64`). Not declared: phase
10's other items and the reviews of item 6 are open.

The M4 review (`plan/reviews/2026-12-12-m4-web-app-https.md`) found item 2 unmet on the
native compositions: peers that stop acknowledging after the handshake filled the TCP
table with closed connections and starved the other port for minutes (M4R-1). Fixed
2026-12-12 (decision 0064: the stack resets such connections on a full table):
`m1_sim_https_vanishing` serves the other port throughout (plain ok 1,463, failed 0; HTTPS
ok 55, failed 0; before the fix plain ok 0, failed 909) and `m1_test.py --https` cuts 56
peers off with nftables on each composition. Also fixed: the 503 over the budget is
graceful (M4R-2); item 4 gains `m1_sim_https_deadline`, the twelve
`m1_sim_https_exhausted_*` cases, `_https._tcp` in `m1_test.py` and `m1_sim_https_dnssd`
(M4R-5, -6, -8); item 5's gates forbid `vtr::crypto::` (M4R-4); item 3: a credentials
header carries intermediates and `test_only`, shipped TLS builds refuse the test
credentials and serve no `/stats` (`web_app_uefi_tls`, `web_app_tap_tls`; the test builds
are `*_tls_test`), and the key must match the leaf (M4R-7, -8). With P10T-1's fix,
24 clients that request KeyUpdates and never read give their HTTPS slots back at the idle
deadline (`m1_sim_https_keyupdate`, M4R-9).

The M4 re-review (`plan/reviews/2026-12-12-m4-rereview.md`) found item 2 still unmet on
the native compositions: peers that keep a small window open and read the server's
flight slowly after it closes them never time out, so decision 0064 did not reclaim them
and 48 of them held the table (M4RR-1). Fixed 2026-12-12 (decision 0065: the
application's drain limit, 2 s in the web app; its ABORT, carried out only on a full
table): `m1_sim_https_slow_readers` (48 such TLS peers, a connection each every 10 s:
under attack plain ok 1,461 failed 0 with the table at 48 of 48; afterwards plain ok
1,511 failed 0 and HTTPS ok 59 failed 0; 481 orphans reset; killed with the limit
removed) and the re-review's netstack repro. Also fixed: with SYN cookies a SYN on a full
table gets its cookie and resets nothing (M4RR-2); a zero-window closed connection whose
peer answers the probes is not reset by the stack (MUST-37, M4RR-3); item 3: configuring
the shipped TLS image without credentials fails unless throwaway ones are asked for by
name (`VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS`, set by the image presets; the image says so
at boot; M4RR-4); the Linux TLS builds refuse a wrong or malformed key, a bad chain and
bad port options at startup (`m1_tls_startup_refused`, M4RR-5); the frame pools have no
fallback with all 24 TLS connections past their handshakes (`m1_sim_https_keyupdate`:
16 KiB class high water 25 of 40, M4RR-6). After these fixes `m1_uefi_https` and
`m1_uefi_https_shipped` (throwaway credentials asked for by the preset) pass on
kvm-x86_64; `tools/ci.sh all` was not run.

The twin's tests fit the tiers (2026-12-13; the numbers above are from the larger sizes
before). The fault matrix runs one test per row at the same size (`m1_sim_https`,
`m1_sim_https_<row>`). The others run at the smallest size that keeps their claim and the
mutations cited above, all still killed (`tools/mutate.py`): `m1_sim_https_budget`
floods each port for two minutes beside 200 HTTP and 40 HTTPS clients (443 flooded: 24
held, plain ok 204 failed 0; 80 flooded: 24 held, HTTPS ok 39 failed 0);
`m1_sim_https_vanishing` measures two minutes per port (plain ok 204, HTTPS ok 40, none
failed); `m1_sim_https_slow_readers` 30 s of attack with 500 plain clients, the table
now checked at 48 of 48 (plain ok 144 failed 0; afterwards plain ok 376 and HTTPS ok 48,
none failed; 121 orphans reset); `m1_sim_https_keyupdate` 24 clients asking 1,100
KeyUpdates each through 512-byte windows (24 held at 10 s, 0 at 70 s, HTTPS ok 41 after;
16 KiB class high water 0 of 40, 4 KiB 27 of 40, no fallback). Under ASan they run
smaller still (`sanitized` in the twin, now `sim/host.hpp`; 3 KeyUpdate clients).

Declared by Claude on 2026-12-13. The owner moved the last-line validation to once M5 is
done (2026-12-13: the runs were taking too long), so item 7's run is now the last line
before M5 is declared. That run covers both milestones. At declaration the outer tier had
passed at the tree, and so had every last-line stage once, though not all at one tree:
- format, deps, compliance, linux-gcc, linux-clang, tidy, linux-tsan, linux-fma and
  kvm-x86_64;
- fuzz (63 targets) and boot-netns;
- kvm-x86_64-1core, qemu-aarch64, qemu-aarch64-kernel, qemu-cortex-m and qemu-riscv32;
- linux-aarch64, after its two Python-driven tests were fixed to run through the
  emulator;
- packages and standalone (97);
- release, after three READMEs were completed;
- linux-asan, its last failures fixed and the fixed tests passing alone.

Still open: the AArch64 TLS image has not been run. Phase 10's other open items
(benchmarks on a quiet machine, the hazards record, QUIC's handshake interface, the
independent security review) do not gate M4.

## M3 definition

Portable and constrained ([phase 8](done/phase-08-second-arch-m3.md)). M3 is reached
when all of these hold:

1. **A second architecture.** The M1 application builds from the same source for
   AArch64 UEFI and passes its QEMU test there (`m1_uefi` under `qemu-aarch64`), with
   the portable libraries unmodified between architectures (decision 0036).
2. **Native multicore.** A queue pair per core runs on both no-OS architectures
   (`mq_echo_uefi`, decision 0037), additive to the single-core profile.
3. **A constrained profile.** A no-heap, no-OS coroutine application with bounded frame
   storage runs on an emulated Cortex-M33 (`mps2-an505`; decision 0038), and every
   portable library links for 32-bit Arm.
4. **Implemented means [rules.md](rules.md#what-implemented-means)**, and the
   `adversarial-review` skill has been run in fresh sessions over what the phase added
   (networking, architecture, time and numerics); its findings are fixed with
   failing-first tests or carried to the next phase.
5. **Declared by Claude** (the owner's direction of 2026-12-08), after `tools/ci.sh all`.

Declared by Claude on 2026-12-09, after the three M3 reviews' findings were fixed or
carried and `tools/ci.sh all` passed. Carried to phase 9, not part of M3: the review
findings listed there (among them no cross-core wakeup on the no-OS platforms, M3A-6,
and the NEON scans not yet run on Arm hardware, M3N-12). No release accompanies M3: the
libraries stay at preview 0.4.0 until the next release milestone.

## M2 definition

Scale and standalone releases ([phase 7](done/phase-07-multicore-m2.md)). M2 is reached when
all of these hold:

1. **Multicore.** Executors run one per core with bounded cross-core messaging and
   targeted wakeups (hosted; native bring-up is phase 8), and the single-core and M1
   profiles did not grow (their footprint gates forbid the multicore pieces).
2. **The HTTP/1.1 client** exists, with prepared headers and buffered requests and
   responses; **an SNTP client and server** exist.
3. **Standalone releases.** The M1-path libraries are released standalone as preview
   0.4.0: each installs as a package a consumer builds against (`tools/ci.sh packages`),
   passes its gates and `compliance.py check`, keeps the M1c definition, and its release
   notes name every hazard its README lists (`tools/ci.sh release`).
4. **Benchmarks against tuned alternatives** are harnessed and their results published
   in `research/benchmarks/m2.md`, including where vtr loses.
5. **Implemented means [rules.md](rules.md#what-implemented-means)**, and the
   `adversarial-review` skill has been run in fresh sessions over what the phase added;
   its findings are fixed with failing-first tests or carried to the next wave.
6. **Declared by Claude** (the owner's direction of 2026-12-08: Claude declares
   milestones; open items go to the next wave), after `tools/ci.sh all`.

Declared by Claude on 2026-12-09, after the phase 7 adversarial review's findings were
fixed or carried and `tools/ci.sh all` passed (14 stages, packages and release included).
Carried to phase 8, not part of M2: the published comparison runs and the benchmark
timings, which need a quiet machine (the machine was shared all through phase 7); ntpd
interop and the RFC 4330 matrix; the review findings listed in phase 8.

## M1c definition

M1b was declared on 2026-12-07 with every gate passing. A review of the code the same day
(not of the checklists) found a confirmed TCP stall, further bugs, failure paths that spin
or drop silently, mechanisms shipped half-built, and 339 compliance-matrix rows claiming a
requirement with no test. M1c is the same application and scope as M1 and M1b, with
"implemented" meaning what [rules.md](rules.md#what-implemented-means) says. The work is
[phase 6c](done/phase-06c-m1-hardening-m1c.md).

M1c is reached when all of these hold:

1. **No known bug.** Every bug in phase 6c sections 1 and 2 is fixed, each with a test
   that failed before the fix.
2. **Failures are handled.** For every pool, queue, timer heap and socket operation on
   the M1 path there is a test with it exhausted and one with it failing forever; no loop
   spins, no drop is uncounted, no protective timeout can be silently absent.
3. **No hazard from a deferral.** Path MTU, coroutine frame storage, fixed limits, test
   services in the image and periodic polling are resolved as phase 6c section 3 states,
   or listed under "Known hazards" with the owner's approval.
4. **The platform fails loudly.** On QEMU, a stack overflow, a null dereference and a
   write to code each end in a diagnosed exit.
5. **Claims are evidence.** `tools/compliance/compliance.py check` passes in CI: every
   row marked implemented names a test that exists, and every other row says `partial`,
   `untested`, `deferred (owner, date)` or `not offered`. No MUST in scope is `partial`
   or `untested`.
6. **Performance is measured on a quiet machine**, the phase 6c section 5 items are
   adopted or rejected with `tools/perf/ab.py` numbers, and the M1b targets (decision
   0023) still hold.
7. **Someone who did not write it has attacked it.** The `adversarial-review` skill, run
   in a fresh session over the M1-path code after the fixes, reports no confirmed or
   plausible bug that the owner has not deferred.
8. **The owner declares it.** M1c is not self-declared by the session that did the work.
   Changed by the owner on 2026-12-08: "i don't want to declare M1c, i want you to do
   so". Claude declared it that day, after both review passes and `tools/ci.sh all`;
   open findings went into phase 7 by the owner's rule that they go to the next wave.

The 24-hour soak stays deferred (owner, 2026-12-07) and is not part of M1c; it moves to
phase 12 (12b since the split of 2026-12-13).

## M1b definition

*Declared 2026-12-07 and superseded by M1c: the criteria below were met as written, and
the review that followed showed they did not establish correctness.*

M1 proved the slice works. M1b makes it complete: the same application and scope (IPv4,
DHCPv4, mDNS host name, HTTP/1.1 server, three compositions, single core), with every
library on its path finished to the release criteria for that scope instead of a tested
subset. It comes from the post-M1 review (2026-12-07), which found that phases 4 to 6 were
marked done while missing parts of the every-phase rules (fuzzing, benchmarks), with a
predictable TCP ISN secret, without a simulated composition, and with performance
claimed but never measured.

M1b is reached when all of these hold, each checked by a test or a recorded measurement:

1. **Release criteria.** Every M1-path library (`core` through `telemetry`, `virtio`,
   `uring`, the platform) meets the every-phase rules ([rules.md](rules.md)), and `tools/check-release`
   verifies the mechanical parts in CI (standalone build, test and benchmark targets, fuzz
   target for each untrusted-input parser, standalone example, README sections,
   footprint gates, freestanding link).
2. **Standards compliance at requirement level.** For each specification in the standards
   register that M1 implements, a compliance matrix lists every MUST and SHOULD of the
   implemented subset with its status and the test that covers it. No MUST is unmet; every
   unmet SHOULD has a recorded reason. Deviations that remain are listed in the M1b
   decision record.
3. **No predictable secrets.** An entropy source exists in all three implementations
   (bare metal, Linux, simulator) and passes one contract suite; TCP ISNs use a keyed PRF
   (RFC 6528), and every secret or seed in the M1 libraries comes from it, with no config
   default.
4. **Deterministic whole-application testing.** The M1 application also runs as a
   simulated composition in ctest: fixed seeds, the link fault matrix, at least 1,000
   clients, and at least 7 days of virtual uptime with DHCP renewals, without growth in pool
   usage, slot usage or timers.
5. **Fuzzing.** Every untrusted-input parser and the stateful TCP input path has a fuzz
   target; a recorded campaign of at least one CPU-hour per target finds nothing open, and
   the corpora replay in every CI run.
6. **Interoperability and impairment.** The M1 test passes against a second DHCP server
   and a second mDNS resolver implementation, HTTP load generators drive all three
   compositions, and the TAP and QEMU compositions pass the M1 test through `tc netem`
   loss, delay, reordering and duplication.
7. **Soak.** *Deferred indefinitely by the owner (2026-12-07); not required for M1b.*
   The bootable composition runs 24 hours under continuous mixed load with lease
   renewals, with constant memory and no errors (run on demand and before M1b is declared,
   not in every CI run).
8. **Performance measured and acted on.** Benchmarks exist for every hot path, end-to-end
   throughput and latency of all three compositions are measured against the Linux kernel
   stack on the same machine, the targets set from those baselines in a decision record are
   met, and each performance change landed with before and after numbers.
9. **Pay-for-use held.** The M1 footprint gates still pass, and each new feature in this
   phase (Nagle, delayed ACK, offloads, reassembly, streaming bodies) is either free when
   unselected or its cost is stated in a decision record.
