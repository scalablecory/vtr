# Plan history

What landed, newest first. `PLAN.md` keeps only the current status and the date of the
last change; when a phase or milestone changes status, add a line here in the same
commit. The finished phases' work items are in [done/](done/).

Until 2026-12-09 this record was the "Last updated" line of `PLAN.md` (one line of
7,269 characters). It was moved here split at its semicolons, grouped by phase, each
fragment capitalized, wording otherwise kept (review 2026-12-09, P-1).

## M5 declared (2026-12-28)

- M5 (the hello-web showcase) declared by Claude: phases 11 and 11b closed 2026-12-27 and
  12g 2026-12-28, hello-web serves the dashboard on every host it builds for, and the
  complete last-line run `20261228-082157-3346587-15ead4` (3585 s of 3600) passed every
  stage at the tree (it also stands for M4's, whose last-line validation the owner moved
  to once M5 is done).
- The three fixes before that run: the console-stall demo's timing under load, QEMU user
  mode's abort line in a captured child's stderr, and a standalone configure killed at
  its share deadline (`4b8c87f0e`); recorded in `plan/tools.md`.
- `tools/ci.sh status last-line` still names stages whose units the run's shares left
  (tidy, linux-asan, linux-clang, interop-runner, the fuzz build, release and packages,
  a few QEMU and aarch64 groups): completed last-line runs at the same tree add them to
  the ledgers, so further runs follow with the tree unchanged.
- M5b (phase 12i) is next.

## Phase 12g, the hello-web showcase, done (2026-12-28)

2026-12-28: phase 12g (the hello-web showcase) done: its last items (what a live
operation waits on, decision 0244 amendment A4) landed; the leftover gaps moved to 12h
(hello-web's mutation reruns, live-waits gaps and tests, the theme's lanes under protan
vision in 12m, format_hex in 12j, the theme guide and time.local in 12l, netvsc's loop
in 13g, HTTP/3 flow-control credit in 11e).

## Phase 11, HTTP/2, QUIC and HTTP/3, done (2026-12-27)

2026-12-27: phase 11 (HTTP/2, QUIC, HTTP/3) done: its last items (one same_authority, the
server_impl split, HTTP/3's idle bound and acknowledged close) landed; the slow-addresses
hazard moved to 11e.

## Phase 11b, the I/O model, done (2026-12-27)

2026-12-27: phase 11b (the I/O model) done: its last item, the accept loop's EMFILE case,
landed.

## Phase 12n, board support pages, started (2026-12-23)

`tools/boards.py` and a page for each of the twelve boards, whose levels come from tests,
plan items and recorded runs. Six runs on a real Hyper-V are the first recorded ones.

## Phase 12l, usage for every library, started (2026-12-23)

Batch 0, the machinery: `tools/usage/usage.py`, the guide's template and procedure,
examples whose output a test compares, the generated `libraries/USAGE.md`, and the release
check that keeps a guide current. No component has a guide yet.

## Phase 12k, speed from the whole-repository review, accepted in M6 (2026-12-23)

- The owner took the lead's recommendations: 12k in M6 beside 12h and 12j; its items 1,
  2, 6 and 9 may start before M5 is declared, 3 and 11 after M5's last line; its item 12
  (FAT and exFAT in runs of sectors) moved to 13f, M8.

## Phases reorganized to follow the milestones (2026-12-17)

- Each open phase now belongs to one milestone, so `tools/plan.py left --milestone MN`
  lists that milestone's work (the owner's request to review the plan for cohesion).
  M5 is 12g, 11 and 11b (12d's server-sent events and 13j's T1, T2, T3, T6 and T9 moved
  into 12g); M6 is the new 12h (hello-web performance: the pool, arena, I/O-path,
  routing and benchmark items from 12g, 12d, 11, 11b and 13k); M7 is the new 11d
  (encrypted DNS, from 11); M8 is 13j, 13i, 13f and 13k (13h's A5 driver questions
  moved to 13f, 13k's NUMA item to 15); M9 is 13g, now Hyper-V and Windows (11c's
  Windows backends in, its clouds section and VM targets out to 14); M10 to M16 are
  phase 15 (its method and x86-64) and the new 15b to 15g, one per target; M17 is 13e
  (phase 13's PPS, GNSS and disciplining twin, and the HAT's bench bring-up, moved in);
  M18 is 11c (epoll), the new 11e (pool, WebSockets, BBR, from 11), 12b to 12f, 13, 13c,
  13d, 13h and the new 15h (ZynqMP, which no hardware milestone names); M19 is 14.
  Phase 15's "The owner's items" went to the milestone phases that need them (13g, 13d,
  13h, 15d). Item text, ids and ticks are unchanged.

## Milestones M5 to M7 replaced by M5 to M19 (2026-12-17)

- The owner replaced M5 (everything but hardware and clouds), M6 (hardware) and M7
  (clouds) with M5 the hello-web showcase (closed by its dashboard page), M6 its
  performance, M7 encrypted DNS in hello-web, M8 the Raspberry Pi drivers on QEMU, M9
  Hyper-V and Windows, M10 to M17 one per hardware target, M18 the rest of the
  libraries (placed by dependency) and M19 the cloud images. The phase files are
  unchanged; `plan/milestones.md` names what each milestone takes.

## Phase 12c started (2026-12-16)

- Phase 12c, in progress: IGMPv3 on the host side (RFC 3376) and IPv4 link-local
  addresses (RFC 3927: the `linklocal` library, the hosts' fallback after 10 s with no
  lease, DHCP's BROADCAST flag while none is held, decision 0112) landed, with
  `hello_web_link_local_qemu`.

## Phases 10, 12 and 13b closed (2026-12-14)

The owner approved `plan/reviews/2026-12-14-phase-closures.md` (all six questions).
- Phase 10 closed: M4 was declared on 2026-12-13. Its leftovers moved word for word to
  12b (the secret-wipe and constant-time remainders, the independent security review),
  12c (the phase 9 hazards), 13g (the AArch64 TLS image), 13k (benchmark numbers,
  M4R-11's `abort()`) and 15 (the GitHub workflows' run); the last-line run, the
  constrained TRNG and AES-SIV were dropped as carried elsewhere.
- Phase 12 closed: every storage library done; raw flash moved to 13f after its SPI NOR
  item, `nvme`'s interrupts and queues to 13g, exFAT in an image to 12b, the exFAT and
  FAT numbers to 13k.
- Phase 13b closed: its stub removed; its last-line and review conditions are M5's own.
- The ticked items of the open phases moved to `plan/done/` (`plan/rules.md`, "What a
  tick claims"), each leaving a one-line stub.

## Phase 12f, proxies, added (2026-12-14)

- The owner: HTTP and SOCKS proxies that implement streams, one connection factory
  concept shared by a direct TCP connect and a proxy connect over it, and the `http`
  client on the factory. Part of M5.

## The minimal API gets priority (2026-12-13)

- The owner: the minimal API is given priority, after the foundations it builds on.
  Two lanes, one per build slot. The priority lane runs 13h's caller-specified arenas
  and code items, then 13j's E1 to E8, then 12d `web` through coroutine handlers
  (URI parsing, routing, host compositions with `vtr_app` and the hello world, the run
  command). The other lane runs 13f's remaining drivers and the rest of 13h.

## The owner's items moved to M6 (2026-12-13)

- The owner: items that need the owner move into M6. Phase 15 gained "The owner's
  items": 13h's approvals (A4, E4, C10), the runs in 11c's Windows VM, 13d's listening
  and sound choices, and loading `mac80211_hwsim`. The software around each stays in
  its phase. hostapd 2.11 and its libnl and OpenSSL headers were set up without root,
  under `~/.local/opt`.

## M5b folded into M5 (2026-12-13)

- The owner: everything in M5b is part of M5. M5 is now every phase but 14 (clouds,
  M7) and 15 (hardware, M6): the boards on emulation (13b, 13f) first, then the order
  in `PLAN.md`. Its one last-line run, which also stands for M4's, moves to the tree
  that closes the last of those phases. M6 and M7 start after M5.

## M5b and M7 added; M6 is hardware bring-up (2026-12-13)

- The owner: hardware bring-up is a milestone of its own, and all non-hardware work
  belongs to M5b.
- Cloud accounts are M7 (phase 14: AWS, Azure, and the measurements that need a cloud
  host).
- Hyper-V moved from phase 14 to phase 15, so it is now in M6.
- The multiple-interface implementation moved from phase 14 to 12c, because 13c's
  Thread item needs it inside M5b.
- M5b is every phase but 14 and 15. M6 and M7 both start after M5b, and independently
  of each other.
- The owner: M6 is bring-up only ("the code is as done as it can possibly be; now we're
  turning subsystems on one by one on real hardware"). So:
  - every piece of code phase 15 was to write moved to a new phase, 13k (M5b), against
    QEMU or models with their unconfirmed points listed. That covers the board bring-up
    images, PL011 DMA, hardware timestamps, NUMA, the firmware record, entry paths,
    A72/A76, BCM2711, the 4B's PCIe and GENET, BCM2712 and RP1's services, the rpi-4b
    and rpi-5 compositions, Wi-Fi, Bluetooth, multimedia and ESP32;
  - the cloud code went to 13g: ENA, MANA, images, metadata clients and the `uring`
    NIC features;
  - phases 14 and 15 now only turn things on and verify them.
- Hyper-V's pre-work went to phase 13g (M5b): the enlightenments and VMBus on QEMU/KVM,
  NetVSC and StorVSC against a simulated host, a VHDX image and a `hyperv-x86_64`
  composition with its twin. Phase 15 keeps only the run on a real Hyper-V host.

## Phase 12e added (2026-12-13)

- A transactional store (files, ordered collections, embedding collections, optimistic
  concurrency; `txstore`, with the generic reductions in `reduce`), from a discussion
  with the owner. The owner wants it done before hardware work, as one component, with
  the Pi Zero 2 W as its smallest RAM target, read-only searches on every core and
  threading as a configuration; the remaining design choices were delegated to Claude
  (recorded in the phase file). Not part of M5; it runs after 13j.

## Phase 13i: the heap is available to no-OS code (2026-12-13)

- The owner: no-OS images have the general-purpose heap and may use it where
  appropriate; pools and arenas stay preferred where performance calls for them. 13i's
  decision record retires the "no general-purpose heap" freestanding rule.

## Phase 13j added (2026-12-13)

- vtr designed around C++ exceptions in every build, from the research in
  `research/cxx-exceptions-hot-paths.md`. First added as an opt-in mode; the owner
  corrected that the same day: the whole library uses exceptions, appropriately, and it is
  part of the design, not an option. The owner wants it done before hardware work. The
  design choices are recorded in the phase file. Not part of M5; it is the first phase
  after it. The `noexcept` checks went into 13h as D23. The owner also asked for RTTI
  explicitly, so the runtime implements type info and `dynamic_cast`.

## Phase 13i added (2026-12-13)

- A general-purpose heap, from the research in `research/general-purpose-allocator.md`.
  The owner wants huge pages used where the CPU supports them and the heap done before
  hardware work; the design choices were delegated to Claude (recorded in the phase
  file). Not part of M5.

## Phase 13h added (2026-12-13)

- The agent-workability review merged (ad-hoc branch `agent-workability`). The owner
  asked for all of its findings as the next items: phase 13h, in four waves plus
  measuring.

## M4 declared (2026-12-13)

- M4 (HTTPS) declared by Claude. The owner moved the last-line validation to once M5 is
  done: one run before M5's declaration stands for both milestones. The outer tier had
  passed, and each last-line stage once, not all at one tree.
- Phase 13b: every item complete; gaps moved to 13f and phase 15. Done once the last
  line and the M5 review pass.
- Phase 13f, started: the serial-bus concepts, PCIe enumeration on virt and xHCI on
  qemu-xhci (both partial).

## Matter and Zigbee (added 2026-12-13)

- The owner added Matter and Zigbee to phase 13c. Matter starts over Ethernet, which
  needs no radio, then adds BLE commissioning and Thread; its test peer is
  connectedhomeip's `chip-tool`. Zigbee shares Thread's 802.15.4 work; its test peer is
  not chosen yet. Both begin with a decision record, and neither is part of M5.

## The phases restructured (2026-12-13)

Proposed by Claude after a review of what was left through M5, and approved by the
owner the same day. No item was dropped or changed in scope; items moved between files.

- Phase 9 closed: it had no open item, and what its review left was already in phase
  10. It was closed ahead of the last-line run that phase 10's "Fit the test tiers" item
  still owes, so that run remains a condition of M4, not of phase 9.
- Phase 10 cut to M4's gate. Moved out: the NTP discipline miss under load and
  AES-SIV-CMAC to phase 13, EDNS(0) and DNS over TLS to phase 11, the post-quantum
  hybrid key exchange to phase 12b.
- Phase 11b split: 11b keeps the prototype, the verdict, the accepted contract, buffer
  rings and IPv6 hosted sockets; the new 11c has epoll and the Windows backends. 11b's
  prototype now comes before phase 11's HTTP/3 and connection pool (it sat after phase
  11 before).
- Phase 12 split: 12 keeps storage; 12b operability and hardening; 12c the local link,
  interfaces, AF_XDP and the network libraries' external evidence; 12d `compress`,
  `json` and `web`. The navigability review's items left the phases for
  `plan/upkeep.md`. The file was renamed `phase-12-storage.md`.
- Phase 13b split: 13b keeps the boot path, the devices the compositions use, the
  compositions and the reviews; the new 13f has the drivers no composition needs (on
  QEMU's `raspi3b` models or register models), and M5 now needs 13b and 13f; the new
  13g has the virtual-machine items (GICv3, ACPI on Arm, virtio-console, microvm, the
  DHCP server), outside M5 and ahead of phase 14. The RP2350 TRNG, which phase 10's
  entropy item named without an item, got one in 13f.
- The path to M5 is phase 10, then 13b and 13f; the other phases do not gate it.
- Later the same day, three items that waited on 13f moved into it, so that neither
  phase 10 nor 13b waits for 13f: the validation image's PCIe link state, the mailbox's
  framebuffer tags, and the constrained profile's part of phase 10's entropy item.

## Phase 13e (added 2026-12-12)

- The owner's paused ad-hoc branch `gpsdo-hat` (a GPSDO HAT for the Raspberry Pi) was
  merged incomplete as 03e39a1a, at the owner's request. It brought:
  - the libraries `nmea`, `hatproto` and `serial-bus`;
  - extensions to `gpsdo`, `servo` and `clocksim`;
  - the drivers `hal/ti`, `hal/sciosense`, `hal/skyworks` and `hal/rp2350`;
  - the composition `platforms/rp2350-gpsdo-hat` and its twin;
  - the KiCad project, with its schematic and placement done and the routing not.

  Its decisions 0064 and 0065 became 0086 and 0087. The branch closed as merged, and
  its 28 open items became phase 13e, placed by Claude under the delegation, outside M5.
  Board bring-up was added to phase 15.

## Phase 13d (added 2026-12-12)

- The owner's ad-hoc branch `research/smartvektor-patents` (Contour, parametric audio
  inspired by the DigiZoid ZO) merged as f7be1444. It brought eleven experimental `media`
  components, the `contour-wav` application, and decisions 0082 to 0085 (proposed). The
  branch closed as merged, and its 29 open items and the close-out's recommendations
  became phase 13d, placed by Claude under the delegation. The phase is outside M5.

## Phases 11b and 13c (added 2026-12-11)

- The gap review (`plan/reviews/2026-12-11-gaps/`, ad-hoc branch `gap-review`, merged
  as 48a07336) was placed in the plan by Claude under the delegation. Its findings went
  to items in phases 10 to 14. Two phases are new:
  - **11b**, one I/O model over more backends, judged on a prototype (decisions 0053 and
    0054);
  - **13c**, radio networks on simulation, outside M5.

  `plan/rules.md` gained the external-test-evidence rules (GAP-35 to GAP-37). IOCP moved
  from phase 14 to 11b.

## Phase 12 (from 2026-12-11)

- Phase 12 started alongside phase 9 with its storage items: decision 0051 (proposed),
  `io::block_device` and its
  contract, `block` (memory device with power-loss and corruption injection, slices),
  `uring::block_file`, virtio-blk (on QEMU in `storage-demo`), `partition` (MBR, GPT) and
  `fat` (FAT12/16/32, long names, crash sweeps). nvme, exfat and the review stay open.

## Phase 11 (from 2026-12-11)

- 2026-12-11: phase 11 started with HTTP/2 (decision 0048): the `http2` library (HPACK,
  the RFC 9113 connection in both roles, RFC 9218 priorities, prepared HPACK sets, server
  and client adapters, cleartext with prior knowledge) passing h2spec 2.6.0 (146/146) and
  curl. TLS with ALPN, streaming handlers and its adversarial review remain.

## Phase 9 (from 2026-12-10)

- Phase 9 started on the owner's goal of 2026-12-10 ("Execute the plan thoroughly through
  M5"), with the delegation of 2026-12-09 in force again: Claude decides and records
  scope moves and deferrals until M5 is declared. The carried review findings come first.

## Phase 8 and M3 (2026-12-09)

- M3 declared by Claude after `tools/ci.sh all` passed: the M3 definition written in
  plan/milestones.md; the final review run as three fresh sessions (networking,
  architecture, time and numerics, `plan/reviews/2026-12-09-m3-*.md`), its confirmed
  bugs fixed with failing-first tests and mutations (among them a FIN probe never resent,
  1xx final statuses, the proxy's connect deadline, virtio notify offsets past queue 7,
  the GPSDO feed-forward learning at a constant temperature), the rest carried to phase
  9; phase 8 done and phase 9 next.

- Phase 8 started (the owner's 2026-12-09 delegation: execute through M5). The second
  architecture: `devicetree`, `hal/aarch64`, `platforms/aarch64-uefi`, the shared UEFI
  runtime and image tools, and the arch-neutral platform names (decision 0036, which also
  settles the driver structure). The M1 application builds unchanged for AArch64 and
  passes its QEMU and interop tests there (preset `qemu-aarch64`). GICv3, ACPI on Arm and
  an entropy fallback moved to phase 13b.

## After M2 (2026-12-09)

- The review of the code and of sessions S4 to S6
  ([reviews/2026-12-09-s4-s6.md](reviews/2026-12-09-s4-s6.md), ad-hoc branch
  `review-s4-s6`):
  - Tools, hooks, the harness, CLAUDE.md and the skills fixed as it recommends.
  - Finished phases moved to `done/`, and this file split out of `PLAN.md`.
  - Its open findings are in phase 8, with the open items of the merged `ntp-math` and
    `color` branches.
  - The multi-source NTP client is in phase 13.
  - Merged into main as 72b0ef8.
- Decisions 0031 (exact stability estimators, wide integers, the `time` area) and 0032
  (GPSDO clock architecture) accepted by the owner.
- The owner's HTTP pipelining note fitted to the code and added to phase 11, ahead of
  HTTP/2: a decision record, gather writes in the stream contract, the pipelined client,
  a flush reservation, `Expect: 100-continue`, optional per-request timing, tests, a
  benchmark, and the server batching pipelined responses.
- The owner's Raspberry Pi inventory added to phase 15, one item per component, grouped by
  layer and mapped onto `libraries/platform`, `hal/` and `platforms/`. The three board
  items became the section. Two new open decisions (HAL structure, device firmware) and
  a risk (undocumented silicon).
- The plan reorganized for emulation before hardware (the owner's direction: final
  bring-up after everything else, as much as possible on QEMU first):
  - New phase 13b and milestone M5 ("boards on emulation"). It holds the BCM2837 silicon
    on QEMU `raspi3b`, GIC-400 and Cadence GEM on `xlnx-zcu102`, PCIe, USB (DWC2, xHCI and
    class drivers), SD, SDIO, SPI NOR, and `e1000e` and `igb` as the first physical NIC
    drivers. RP1 and the other publicly specified blocks get register models.
  - Real machines became M6.
  - The driver structure decision, typed registers and DMA domains moved to phase 8.
  - Phase 15 is reduced to verification on boards, plus the drivers with neither
    emulation nor public registers (GENET, the STB PCIe root complex, VL805, BCM2712,
    CYW43xx, multimedia).
  - Phases 14 and 15 keep their numbers, so the decision records citing them stay right.

## Phase 7 and M2 (2026-12-08 to 2026-12-09)

- M2 declared by Claude after `tools/ci.sh all` passed: the 27 M1-path components released
  at preview 0.4.0 with every README hazard in their release notes, the M2 definition
  written in plan/milestones.md, phase 7 done and phase 8 next with the carried findings
  first.
- Phase 7: the adversarial review of the phase, four fresh-context reviews: HTTP request
  smuggling and response splitting, a core-cache out-of-bounds write, ntp
  timer-exhaustion and leap-second faults, a model-checker blind spot, overlapping
  memory-map descriptors, an unbounded firmware loop, limit arithmetic in paging and the
  TSC, and 11 check-deps bypasses fixed with failing-first tests; the rest carried to
  phase 8.
- Decision 0030's comparison harnesses written and smoke-run (published runs carried).
- Multicore on the host (one pinned executor per core, model-checked rings and wake flag,
  doorbells, SO_REUSEPORT; decision 0029).
- The `ntp-math` branch merged (the time/ area).
- SNTP (`ntp`) on its timebase, chrony interop both ways, ntpd interop open.
- The HTTP client, its examples, prepared requests and request buffering done.
- The carried 6c findings all fixed (uring cancels by key at close, UEFI MMIO mapped
  uncached by page, no pool calls after a failed ExitBootServices).
- Libraries grouped into areas `core`, `io`, `net`, `platform` (decision 0024).
- The compile-time HAL done (decision 0025): host-OS code, the virtio driver and the UEFI
  platform's CPU and firmware code are in `hal/` (`linux`, `virtio`, `x86_64`, `uefi`), the
  platform is the composition root, `machine` concepts constrain virtio, and check-deps
  refuses OS and hardware headers or inline assembly elsewhere (running the entropy
  instructions on the host found a missing asm early-clobber).
- Endpoints are address-family generic (decision 0026: an `io::endpoint` concept,
  `datagram_info<E>`, the contracts proven over a second family).
- Write options are in the stream contract (decision 0027: flush, and a shutdown whose FIN
  rides on the last TCP segment; io_uring links the shutdown after the send).
- `net::stack` pays per protocol (TCP, reassembly and IGMP behind compile-time hooks, a
  UDP-only composition footprint-gated).
- Prepared header sets and responses (decision 0028: a compile-time set is exactly its
  bytes, invalid fields fail to compile).
- Telemetry has gauges and a stable text format.
- `topology` and `topology-linux` discover CPUs, caches and NUMA nodes.
- Decisions 0025 to 0030 accepted by the owner.

## M1c (2026-12-08)

- M1c declared, M1-path libraries at preview 0.3.0, phase 7 started (decision 0024
  accepted; the 503-then-reset fixed with `lingering_rejections`).
- A second review pass over the runtime libraries found a shutdown use after free (now
  `exec::drain`, HTTP sends end at stop), `task_scope` join races and unsaturated time
  arithmetic, all fixed.
- UDP multicast defaults to TTL 1 (the owner declined the deviation) and a TTL of 0 is
  refused.

## Phase 6c (2026-12-07 to 2026-12-08)

- Phase 6c: the adversarial review's findings fixed: a receive loop that spun on a closed
  or failing device, a silent zero-window peer holding a connection (and turning off SYN
  eviction) forever, zero-window probes and FINs left unacknowledged, an unbounded virtio
  MAC read, DHCP broadcasting at loop rate on a double fault; the 503-then-reset and the
  bulk services' missing timeouts recorded as open.
- Section 6 done: a coverage rerun (94.4% of lines), with forked test children's profiles
  now written, whose uncovered paths got tests in mDNS, netstack, HTTP and DHCP; the mDNS
  one found the responder claiming its name with no probe sent when its buffer pool was
  empty (fixed).
- Section 7 done: the web-app performance table rerun at low load (every 0023 target
  holds) and the soak status stated, decision 0022's deviations each tested, stale
  comments and API hygiene fixed, every library README states its fixed limits,
  allocation, frames per operation and known hazards.
- Exhaustion tests per pool, the transmit ring and the timer heap in the M1 twin, with
  "pool empty" and "timer heap full" columns in its fault matrix, which found blocked TCP
  output retried every millisecond while the shortage lasted (now backing off to 64 ms).
- TCP peer-behaviour tests for every exchange and a differential run against Linux's TCP
  through TAP, which found two TCP bugs (a lost SYN-ACK was not resent on the peer's
  repeated SYN; ACKs sent while retransmitting were numbered below the peer's window, so
  two retransmitting connections could time each other out).
- One behaviour per test case (sync, pools, time, udp and the TAP device fully covered;
  bundles split; contract suites run one test case per case), which exposed checks the
  bundles never made and two that passed by accident.
- The compliance check runs in CI.
- Every compliance claim cites a test (`compliance.py check` ok), with about 150 new test
  cases, a virtio device that checks the driver-side rules in every test, and the subnet
  broadcast, which was dropped, now accepted.
- Section 5 done: a performance baseline taken twice; the Internet checksum eight bytes
  at a time (five times faster); HTTP reads take one deadline per phase and chunked data
  moves with memmove; io_uring enters only when completions wait, TCP_NODELAY is the
  application's choice, the TAP reports its MTU; multishot I/O, registered descriptors,
  VirtIO ring capacity and the simulator's limits measured and recorded where not
  adopted; the first-fit heap shown off request paths; token benchmarks replaced and the
  harness reports medians; an HTTP lingering close that held two connection buffers was
  found and fixed on the way.
- Section 4 done: the UEFI image runs on its own guarded stack with IST stacks for #DF,
  NMI and #MC, has page permissions (text RX, rodata RO, the rest NX, null unmapped) with
  page faults reported by kind, uses every conventional memory region with a
  composition-sized heap, shares one interrupt frame definition, and has a measured
  word-wise runtime; a TCP receive stall under reordering (out-of-order ranges past a full
  set were forgotten) was found and fixed on the way.
- Section 3 done: coroutines destroyed after being woken are safe, loop budgets and stack
  table sizes are the composition's, test services only in test builds, virtio
  DEVICE_NEEDS_RESET watched, per-socket IP TTL with mDNS at 255, QU answers multicast
  when stale, no window scaling off-link until PAWS, an optional DHCP initial delay, no
  polling tasks (an idle image takes one timer wakeup per 30 s), executor contracts
  enforced, HTTP 503 over capacity.

## 2026-12-07 and before

The first four lines are phase 6c work, dated 2026-12-07 in the original line.

- Coroutine frames from bounded size-class pools (phase 6c).
- IPv4 path MTU discovery with black-hole detection (phase 6c).
- Phase 6c section 2 done: no retry loop spins on a failure, TCP output waits for frames and device
  room, deadlines that fail to arm are handled.
- Phase 6c section 1 done: every listed bug fixed with a test, including the TCP zero-window probe
  stall, unbounded Reno cwnd, the unbounded virtio reset wait and receive truncation.
- The code review after M1b found bugs and gaps in work marked done: phase 6c and
  milestone M1c added and next.
- "Implemented" defined in plan/rules.md.
- Precision time is now phase 13, clouds 14, and physical hardware 15, last.
- The owner reviewed decision 0022: IPv4 path MTU discovery and six smaller changes join
  phase 6c, slow-sender defence is scheduled in phase 12.

## Ordering of the finished phases

Moved from `PLAN.md`'s "Ordering" on 2026-12-09, unchanged:

- Phase 3 (native boot) is independent of phases 4 and 5 (portable protocols, developed and
  tested on the host). They run in parallel and converge in phase 6.
- Linux with io_uring is a first-class target from phase 2, not a later port. Every I/O
  abstraction on the M1 path has a Linux implementation, a no-OS implementation and a
  simulated one before M1 is declared (see [rules.md](rules.md)), and Linux is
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

## Status-row details

Moved from `PLAN.md`'s status table on 2026-12-09:
- Phase 5: done, with streaming bodies and retain/detach/forward carried into phase 6b.
- Phase 6b: done as declared (24-hour soak deferred indefinitely by the owner); the review
  that followed found the gaps that are phase 6c.
- Phase 6c: done; M1c declared 2026-12-08 (by Claude, at the owner's direction). Two
  adversarial review passes; every finding fixed with a test or carried into phase 7.
  M1-path libraries are preview 0.3.0.
- Phase 7: done; M2 declared 2026-12-09 by Claude (the owner's delegation), open review
  findings and quiet-machine measurements carried to phase 8 (carried 6c findings fixed;
  library areas, telemetry, topology, the compile-time HAL, generic endpoints, write
  options, the `net::stack` split, prepared headers, buffering and the HTTP client done;
  decisions 0025 to 0030 accepted; client examples, SNTP, multicore, core caches,
  comparisons harnessed, the adversarial review run and its findings fixed or carried to
  phase 8; M1-path libraries released at preview 0.4.0).
- Phase 8: done; M3 declared 2026-12-09 by Claude (AArch64 runs the M1 app, decision
  0036; NEON scans; multicore with a queue pair per core on both architectures, decision
  0037; the Cortex-M33 constrained profile, decision 0038; typed addresses and DMA
  domains, decision 0039; the final review's open findings carried to phase 9).
- 2026-12-10: the ad-hoc branch `rp2350-riscv` merged into main as 0258e7f at the
  owner's request. It adds the RV32 constrained profile for the RP2350's Hazard3 cores:
  `qemu-riscv32`, `hal/riscv`, `platforms/riscv32-virt`, and decision 0041 (proposed).
  Its open items (review, external interrupts) are in phase 9. Phase 15's RP2350 item
  now covers both kinds of core.
- 2026-12-11: phase 13 started. The full NTP client (decision 0056, proposed) with its
  simulated twin and chrony comparison, interleaved mode in client and server, the
  `oscillator` library (decision 0058, proposed), windowed stability estimators, and
  the carried items (stability EDF and bias, decision 0057; gpsdo temperature and EFC
  gain in the running loop, decision 0055; fmath NM-4 to NM-6).
- 2026-12-11: phase 13b started beside phase 9: QEMU 11.1.4 built from source (decision
  0049), the AArch64 kernel-image platform on raspi3b, raspi4b, virt and xlnx-zcu102
  (decision 0050), `hal/bcm2835` and `hal/cadence`, and the device tree's address,
  interrupt and clock references.

Moved from `PLAN.md`'s status table on 2026-12-11, when the rows were cut back to one
sentence (navigability review, finding 7):
- Phase 9, in progress (started 2026-12-10, the owner's goal: through M5): M3 findings
  and branch leftovers done; the TCP feature set in (timestamps, SACK, ECN, RACK-TLP,
  CUBIC, pacing), SYN cookies, UDP by peer, IPv4 output fragmentation, DHCP options 26
  and 121 and long options; IPv6 (decision 0043) with DHCPv6, its five RFC matrices
  without open rows, SYN cookies and the indexed lookup over IPv6; a DNS stub resolver
  (NTP by name); mDNS over IPv6 and DNS-SD (decision 0044), the web app browsable as
  `_http._tcp`; virtio-net with ECAM, mergeable and indirect buffers and TCP
  segmentation offload; per-core stacks with flow steering over multiqueue virtio
  (`multiqueue-http`); the Linux differential over IPv4 and IPv6 with the extended TCP
  features (D-SACK added).
- Phase 11, in progress: `http2` (h2c, HPACK, RFC 9218 priorities; h2spec 146/146); TLS
  ALPN and the review open.
- Phase 12, in progress (started 2026-12-11): block devices (decision 0051, proposed) on
  memory, io_uring and virtio-blk, MBR and GPT, FAT12/16/32 with power-loss sweeps;
  nvme, exfat and the review open.
- Phase 13, in progress: full NTP client, interleaved mode, oscillator statistics and
  selection, and the carried items landed (decisions 0055 to 0058).
- Phase 13b, started: the kernel-image platform boots raspi3b, raspi4b, virt and
  xlnx-zcu102; BCM2835 drivers and the Cadence UART landed.
- Phases 7 and 8: open findings carried to phases 8 and 9 respectively.
