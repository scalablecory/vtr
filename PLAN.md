# Plan

This is the working roadmap for vtr. It is derived from the draft architecture proposal
(December 2026), which is itself not final: phase order, library names and scope are expected
to change as research and prototypes come in. Update this file when they do.

Last updated: 2026-12-07 (M1 review follow-ups recorded)

## Status

| Phase | Deliverable | Needs | Status |
|---|---|---|---|
| 0 | Foundations: decisions, process, build and QEMU test scaffolding | Host | Done |
| 1 | Buffers, allocation interfaces, I/O contracts, time, simulation | Host | Done |
| 2 | Cooperative executor, async synchronization and io_uring backend, single core | Host | Done |
| 3 | Native boot on QEMU | QEMU | Done |
| 4 | IPv4 network cores: Ethernet, ARP, IPv4, UDP, TCP, DHCPv4, mDNS | Host | Done |
| 5 | HTTP/1.1 | Host | Done (streaming bodies and retain/detach/forward carried into phase 7) |
| 6 | VirtIO-net and the web application on QEMU and on Linux (**M1**) | Host, QEMU | Done |
| 7 | Multicore executor, HTTP client, standalone library releases (**M2**) | Host | Not started |
| 8 | Second architecture and a constrained no-heap profile, on QEMU (**M3**) | QEMU | Not started |
| 9 | Protocol completeness: IPv6, full TCP feature set, DNS | Host, QEMU | Not started |
| 10 | Crypto, X.509, TLS (**M4**) | Host, QEMU | Not started |
| 11 | HTTP/2, QUIC, HTTP/3, connection pooling | Host, QEMU | Not started |
| 12 | Storage, filesystems, operability, hardening | Host, QEMU | Not started |
| 13 | Hyper-V, AWS, Azure | External hosts | Not started |
| 14 | Physical hardware: RP2350, Raspberry Pi, ESP32, x86-64 bare metal, NICs | Hardware | Not started |

## No blocking on hardware

Phases 0 to 12 and milestones M1 to M4 need nothing but a development machine and QEMU.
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
  simulated one before M1 is declared (see the rules below), and Linux is where most
  development and debugging happens.
- The path to M1 deliberately skips multicore. Executors are single core until phase 7.
- After M1, phases 7 to 12 can be reordered by interest.

## Milestones

| Milestone | Reached when | Phase |
|---|---|---|
| **M1: One web application, no OS and Linux** | See below. | 6 |
| M2: Scale and standalone releases | Executors run one per core with bounded cross-core messaging; the HTTP/1.1 client exists; the M1-path libraries meet the independent release criteria and have published benchmarks against tuned alternatives. | 7 |
| M3: Portable and constrained | The M1 application runs on a second architecture under QEMU, and a no-heap, no-OS coroutine application with bounded frame storage runs on an emulated microcontroller. | 8 |
| M4: HTTPS | The M1 application serves TLS 1.3 with the project's own TLS stack, and a plaintext build contains no TLS code. | 10 |
| M5: Real machines | Hyper-V, a cloud VM, x86-64 bare metal and the Raspberry Pi boards run the application with native networking and out-of-band diagnostics. Open-ended; reached item by item. | 13, 14 |

### M1 definition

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

## Rules that apply to every phase

A phase is done when its exit criteria hold, not when its code exists. For every library a
phase delivers:

- It builds, tests and benchmarks on its own, outside the full tree.
- It has a documented public API, an ownership and cancellation contract, and a standalone
  example.
- Its dependencies obey the dependency rules: no platform imports in portable code, no cycles,
  nothing unrelated pulled into a minimal consumer.
- It has a pay-for-use contract and tests for it: minimal-profile binary footprint, `sizeof`
  and alignment of hot types, allocation counts, and inactive-feature cost.
- Hosted builds pass under ASan and UBSan, and TSan where threads are involved. Parsers and
  untrusted-input paths are fuzzed.
- Freestanding-capable libraries build without exceptions, RTTI, a general-purpose heap or OS
  threads.
- An I/O abstraction (stream, datagram, packet device, clock, memory provider) is not
  considered settled until it has a Linux implementation, a no-OS implementation and a
  simulated one, all passing the same contract test suite. An abstraction with one
  implementation is a guess.
- Every decision it forced is recorded under `design/decisions/`.

Releases before a library meets the full independent release criteria are labeled
experimental. Libraries on the M1 path are built to a correct, tested subset first; phase 9
and later complete them.

---

## Phase 0: Foundations

Goal: make the decisions and build the scaffolding that everything else depends on, without
writing library code.

Design and process
- [x] Import the architecture proposal into `design/architecture.md` and split out
      `principles.md`, `requirements.md` and `performance-targets.md`.
- [x] Define the decision-record format and process in `design/decisions/`.
- [x] Define the research-record format (id, sources, observation, requirement, alternatives,
      verification, acceptance) and seed the register from the proposal's investigation leads.
      Each lead must be checked against its primary source before it is relied on.
- [x] Write the initial threat model.
- [x] Write down the library dependency rules in a form a tool can check.
- [x] Define the pay-for-use acceptance criteria and how they are measured.
- [x] Define the locality and ownership contract template that each library fills in.

Project decisions
- [x] License and contribution policy. Recorded in decision 0001: the license itself is the
      owner's choice and still pending; no external contributions until then.
- [x] Naming: project name, namespace, CMake target and package names, library names.
- [x] Versioning and release topology for independently versioned libraries in one repo.
- [x] Error-handling baseline: `std::expected` or a project type, and the exception policy per
      profile.
- [x] Supported compiler versions and the freestanding feature-probe matrix.
- [x] Where native targets get standard headers. A UEFI target (`x86_64-unknown-windows`)
      has no C++ headers of its own, and the host libstdc++ headers drag in glibc. Options:
      a freestanding libstdc++ or libc++ build, a project-supplied minimal set (`<coroutine>`,
      `<cstdint>`, `<span>`, `<expected>`, ...), or an ELF target converted to PE.
- [x] M1 target: architecture, QEMU machine type and boot method. Recommendation: x86-64,
      UEFI, VirtIO over PCI, single core, because it matches the KVM target the project
      cares most about and runs accelerated on an x86-64 development host. AArch64 `virt`
      follows in phase 8.

Build and tooling
- [x] Root CMake project, per-library target conventions, exported package configs.
- [x] Presets for hosted Linux (GCC and Clang), sanitizer variants and a freestanding
      cross-compile smoke target.
- [x] Test and benchmark framework choice. These are development tools, so third-party is
      acceptable; record the decision.
- [x] CI: build matrix, sanitizers, formatting, static analysis, dependency-rule check.
- [x] QEMU in CI: confirm the runner can launch QEMU and attach it to a host-side network
      where DHCP and multicast work (see Known risks). Confirmed on the development machine
      (`tests/integration/netns_probe.py`); the GitHub workflow is written but has not run,
      because the repository has no remote yet.
- [x] Footprint tooling: section sizes, link maps and symbol diffs between profiles.
- [x] Benchmark harness with reproducible configuration and recorded machine topology.

Exit criteria: an empty library added to the tree builds, tests, benchmarks, reports its
footprint and passes CI; a do-nothing QEMU job runs in CI; the decisions above are recorded.

## Phase 1: Core primitives and simulation

Goal: the vocabulary every I/O library shares, testable deterministically from day one.

Libraries: `buffer`, `allocators`, `pools`, `async-io` (contracts only), `time`, `simulation`.

- [x] `buffer`: exclusive owned buffers and leases, borrowed views, retained slices, local
      (non-atomic) and shared (atomic) reference counting, chains and cursors, scatter/gather
      vectors, static storage. Hooks for DMA and registered memory without implementing them.
- [x] `allocators`: backing-memory provider interface, a hosted provider, arena, and the
      interface for independent heaps. A full general-purpose heap can follow later.
- [x] `pools`: typed object pools and bounded buffer pools with move-only leases, checked
      ownership transitions and separate accounting of live, cached and reserved bytes.
- [x] `async-io`: operation lifecycle and completion contracts for stream, datagram, packet
      and block I/O; cancellation model; stale-completion protection; capability discovery.
- [x] `time`: monotonic clock abstraction, deadlines and a timer structure behind an interface
      that lets the timer design be changed later.
- [x] `simulation`: virtual clock, seeded randomness, deterministic event ordering, a
      simulated completion backend, a virtual packet network, fault injection and trace
      replay.
- [x] A minimal coroutine `Task` sufficient to drive the simulation and the cancellation
      tests. Where it lives is a phase 1 decision; it must not drag a scheduler into
      `async-io`. It lives in the new `coro` library (decision 0013).
- [x] Cancellation and lifetime test suite: inline completion, completion before, during and
      after suspension, abandoned operations, late completions, pool reuse.

Decisions to close: shared buffer model; native I/O API shape; coroutine ABI and frame policy
(first cut); allocation API; timer architecture (interface). Closed by decisions 0011 to
0015.

Exit criteria: the cancellation and lifetime suite passes under simulation and sanitizers;
buffer and pool hot types have asserted sizes; `buffer`, `pools` and `time` build
freestanding.

## Phase 2: Executor, synchronization and io_uring

Goal: a single-core cooperative scheduler and the first real I/O backend. The executor must
run identically on Linux over io_uring, on the host under simulation, and later freestanding
on QEMU.

Libraries: `executor`, `sync`, `uring`.

- [x] `uring`: native io_uring implementation (no liburing dependency) with safe operation
      APIs over the phase 1 contracts: ring setup, submission and completion, cancellation,
      timeouts, and TCP stream, UDP datagram and plain file-descriptor read/write operations.
      Feature probing with fallbacks from the start; multishot, provided buffers and
      registered buffers are added in phase 7 behind the same capability model.
- [x] Contract test suites for stream and datagram I/O, run against both `uring` and the
      simulated backend. The same suites are reused for native TCP and UDP in phase 4.
- [x] `executor`: lazy move-only tasks, structured scopes with cancel and join, execution
      budgets, bounded polling of I/O sources, race-free idle transitions, frame allocation
      hooks and fixed-capacity frame storage.
- [x] `sync`: async mutex, semaphore, notification and bounded channels.
- [x] `when_all`, `when_any`, task groups, timers and `yield()` as separately selectable
      facilities.
- [x] An interrupt-safe completion handoff interface, exercised on the host by a simulated
      interrupt source.
- [x] Stall detection and basic task diagnostics.
- [x] Freestanding build of both libraries.

Multicore scheduling, cross-core queues and topology are deferred to phase 7 and must be
additive: the single-core profile stays free of them.

Decisions to close: runtime scheduling policy (single core); coroutine frame policy for
freestanding builds.

Exit criteria: several concurrent tasks with timers, channels and cancellation run
deterministically under simulation; a TCP echo server and a UDP echo server run on Linux
over io_uring and pass the contract suites; `uring` is usable without `executor` and the
reverse; the single-core profile contains no atomics or locks beyond the interrupt handoff.

## Phase 3: Native boot on QEMU

Goal: reach a running executor on the M1 target with a serial console. Runs in parallel with
phases 4 and 5.

- [x] Startup code, linker script, static initialization and the freestanding C++ runtime
      support the toolchain requires.
- [x] Firmware handoff, memory-map validation, paging, exception handlers.
- [x] Interrupt controller, timer interrupt and a monotonic clock source feeding `time`.
- [x] Serial console as the out-of-band diagnostic channel.
- [x] A native backing-memory provider for `allocators`.
- [x] `pci` and `acpi` to the extent needed to find a VirtIO device.
- [x] DMA mapping interface.
- [x] Interrupt-to-executor completion handoff, real this time.
- [x] Image builder (first version) and a test runner that boots an image under QEMU and
      asserts on serial output.
- [x] Boot-stage timing.

Decision to close: platform abstraction (first cut, one architecture).

Exit criteria: a CI test boots an image whose coroutine tasks print timer ticks to the
serial console and then shuts the VM down cleanly.

## Phase 4: IPv4 network cores

Goal: enough of a network stack for M1, written as deterministic state machines and tested on
the host before it ever touches a device.

Libraries: `ethernet`, `ip`, `udp`, `tcp`, `dhcp`, `mdns`.

- [x] Ethernet framing and validation; ARP with a bounded neighbor cache.
- [x] IPv4 with a routing decision for one interface and gateway, ICMP echo, checksums. No
      fragmentation beyond a defined drop or reassembly policy.
- [x] IPv4 multicast receive and transmit, and IGMP membership for the mDNS group.
- [x] UDP endpoints.
- [x] TCP baseline: explicit wrapping sequence types, three-way handshake, retransmission
      with adaptive RTO, flow control, zero-window handling, orderly and abortive teardown,
      Reno congestion control behind a replaceable interface, reassembly that retains ordered
      slices, independent memory budgets. Listening sockets are required; active open is
      useful for tests.
- [x] DHCPv4 client: discover, request, bind, renew, rebind, expiry, and address-conflict
      handling to the extent the RFC requires.
- [x] mDNS responder: DNS message codec, probing and announcing, answering A queries for the
      host name, conflict handling. Written against the datagram contract, so it runs over
      native UDP and over an io_uring UDP socket alike. The codec is shared with the later
      `dns` library.
- [x] Packet interface concept with a simulated adapter and a Linux TAP adapter driven by
      `uring`.
- [x] Native TCP and UDP pass the phase 2 stream and datagram contract suites, so they are
      interchangeable with io_uring sockets beneath any consumer.
- [x] Simulated multi-endpoint tests: loss, duplication, reordering, zero windows, sequence
      wraparound, hostile peers, timer interactions, DHCP server silence and NAKs.
- [x] Interoperability on the host through TAP: ping, a Linux TCP peer, a real DHCP server,
      `avahi` or `systemd-resolved` resolving the mDNS name. (dnsmasq, curl, ping; the name is
      resolved by an independent querier and `dig`, since avahi cannot run unprivileged.)
- [x] A dated standards register of the RFCs and errata implemented
      ([research/protocols/standards.md](research/protocols/standards.md)).

Exit criteria: the stack survives the simulation fault matrix; a Linux process attached to
TAP obtains a lease, is resolvable by name, and exchanges TCP data with the kernel's stack;
the mDNS responder also works over an io_uring UDP socket.

## Phase 5: HTTP/1.1

Goal: the HTTP library, transport-agnostic from the start.

Library: `http` (HTTP/1.1; server required for M1, client completed by phase 7). Depends
only on phases 1 and 2, so it can start on Linux over io_uring sockets before phase 4 is
finished.

- [x] Incremental parser tolerant of arbitrary segmentation, with a portable baseline. SIMD
      fast paths for x86-64 and AArch64 may land here or in phase 7.
- [ ] Connection and request model as concepts: the logical exchange, admission, streaming
      bodies, deadlines, cancellation. Pipelining and trailers may follow in phase 7.
      (Done except streaming bodies, carried into phase 7: bodies must fit the connection
      buffer.)
- [ ] Zero-copy header and body access with explicit borrow, retain, detach and forward
      operations, and retention budgets that charge backing capacity. (Borrow only so far;
      the rest is carried into phase 7.)
- [x] Limits on header size, field count, body size and connection resources; defenses
      against ambiguous framing and request smuggling; slow-peer handling.
- [x] Transport adapter concept, with adapters for the simulated byte stream, io_uring TCP
      sockets and the phase 4 TCP. No dependency on the project's executor, `uring` or TCP
      in the core.
- [x] Parser fuzzing; interoperability tests against independent clients over both
      transports.

Exit criteria: the server answers `curl` and a second independent client over io_uring
sockets and over the native stack on TAP; fuzz and smuggling suites pass; the HTTP core
links no TCP, `uring`, executor or platform code.

## Phase 6: VirtIO-net and the web application (M1)

Goal: put phases 2 to 5 together, on QEMU and on Linux, from one application source.

- [x] `virtio`: PCI transport, feature negotiation, virtqueues, virtio-net with a single
      queue pair, device reset and in-flight buffer lifetime. Tested first against a
      simulated device model.
- [x] `platform`: the composition root that wires boot, memory, interrupts, the driver, the
      network stack and the executor around an application.
- [x] `examples/web-app`: DHCPv4, mDNS and the HTTP server as concurrent tasks; the response
      carries the greeting and the uptime. One application source with three composition
      roots: bootable on QEMU, Linux on io_uring sockets, and Linux with the native stack on
      TAP. Network configuration is a capability the composition supplies, so the Linux
      sockets build starts no DHCP client and carries no code for one.
- [x] `telemetry` first cut: counters dumped over serial or stderr, so diagnosing the network
      stack does not need the network stack.
- [x] The M1 acceptance test in CI for all three compositions, plus boot-to-ready timing and
      per-composition footprint reports with the cross-linkage checks from the M1 definition.

Exit criteria: M1 reached.

## Phase 7: Multicore and standalone releases (M2)

Goal: add scale, and finish the M1-path libraries as products in their own right.

Libraries: `topology` (hosted provider); multicore additions to `executor`, `sync` and
`allocators`; advanced `uring` features.

- [ ] `uring`: batching policy, multishot accept and receive, provided-buffer pools,
      registered buffers and zero-copy send, each capability-negotiated with correct
      fallbacks.
- [ ] One executor per core; bounded SPSC and MPSC cross-core queues; targeted wakeups.
- [ ] `topology`: hosted discovery of CPUs, caches and NUMA nodes, with a single-node
      fallback.
- [ ] Core-local allocator caches and batched remote-return of cross-core frees.
- [ ] HTTP: client, trailers exposed to handlers, SIMD fast paths; from phase 5, streaming
      request and response bodies and retain/detach/forward with retention budgets.
      (Server-side pipelining landed in phase 5.)
- [ ] `examples/hosted-http-client`, and a reverse-proxy example that forwards body chunks
      without copying.
- [ ] Bring each M1-path library up to the independent release criteria.
- [ ] Multicore stress tests; model checking of wakeup registration and the queues.
- [ ] Choose comparison systems and workloads, record baselines, and publish benchmarks
      against tuned alternatives with equivalent semantics.

Decisions to close: multicore scheduling; shared-state and reclamation policy; locality
policy (first cut); heap topology; benchmark commitments.

Exit criteria: M2 reached; the single-core and M1 profiles did not grow.

## Phase 8: Second architecture and constrained profile (M3)

Goal: flush out architecture and hosted assumptions using emulation only.

- [ ] AArch64 on the QEMU `virt` machine: boot, device tree, GIC, generic timer, VirtIO.
      Attention to weak memory ordering and page-size variation.
- [ ] `arch-x86`, `arch-arm` and `device-tree` factored out of what phases 3 and 8 wrote.
- [ ] Multicore startup on both architectures, with one VirtIO queue pair per core.
- [ ] A constrained profile on an emulated Cortex-M machine: startup, linker script, bounded
      coroutine frames, timers, no heap, no MMU, no networking. QEMU does not model the
      RP2350; the candidate is `mps2-an505`, which has the same Cortex-M33 core and TrustZone-M
      (available in QEMU 8.2, checked 2026-12-06).

Decisions to close: platform abstraction (final); standard-library compatibility for
freestanding profiles.

Exit criteria: M3 reached; the portable libraries are unmodified between architectures.

## Phase 9: Protocol completeness

- [ ] IPv6, ICMPv6, neighbor discovery, SLAAC, DHCPv6, PMTU discovery.
- [ ] TCP: window scaling, SACK, timestamps, ECN, SYN cookies, RACK/TLP, CUBIC, pacing.
- [ ] `dns`: asynchronous client and caching resolver; mDNS over IPv6 and DNS-SD.
- [ ] Per-core connection lookup and flow steering with multiqueue VirtIO.
- [ ] Differential testing against Linux across the extended feature set.

## Phase 10: Crypto, X.509, TLS (M4)

Libraries: `crypto`, `x509`, `tls`.

- [ ] Established primitives only, constant-time, with CPU acceleration selected at
      initialization. Validation against published test vectors.
- [ ] An entropy source on each native target.
- [ ] X.509 parsing and path validation.
- [ ] TLS 1.3 state machines, record layer, ALPN and resumption behind a crypto-provider
      interface.
- [ ] Interoperability testing, fuzzing and an independent security review before any
      production claim.
- [ ] HTTPS integration; verification that a plaintext-only build contains no TLS code or
      per-connection state.

Decision to close: crypto provider contracts.

Exit criteria: M4 reached.

## Phase 11: HTTP/2, QUIC, HTTP/3

- [ ] HTTP/2 with HPACK, flow control, stream limits and prioritization.
- [ ] `quic`: transport, streams, recovery, congestion control, migration.
- [ ] HTTP/3 with QPACK.
- [ ] Protocol negotiation and pooled connections across versions, with per-core shards.
- [ ] BBR-family congestion control, WebSockets; WebTransport as standards mature.
- [ ] Verification that single-protocol builds carry none of the other protocols.

## Phase 12: Storage, operability, hardening

Storage is developed against QEMU's emulated devices.

- [ ] `block`, virtio-blk, `nvme` (QEMU's emulated controller), `partition`, `fat`, `exfat`.
- [ ] Power-loss and corruption fault injection for storage.
- [ ] Production operability: crash dumps, watchdogs, graceful drain, image update and
      rollback, configuration and secret provisioning.
- [ ] `web`: the high-level framework (routing, middleware, service lifecycle).
- [ ] Soak, overload-recovery and leak tests across the integrated platform.

Decisions to close: storage model; deployment and operations.

## Phase 13: Hyper-V and clouds

Independent items, done as access allows. None blocks anything else.

- [ ] Hyper-V: hypercalls, SynIC, `vmbus`, NetVSC, StorVSC as needed.
- [ ] AWS: ENA, NVMe, image format, metadata and network configuration.
- [ ] Azure: VMBus, MANA, image format, metadata and network configuration.
- [ ] `iocp` and hosted Windows support.

## Phase 14: Physical hardware

Independent items, done as hardware becomes available. None blocks anything else. Each one
also verifies the hardware assumptions earlier phases recorded.

- [ ] RP2350: the phase 8 constrained profile on the real chip, plus GPIO.
- [ ] x86-64 bare metal with the first physical NIC drivers.
- [ ] Raspberry Pi 4B and 5: board boot, clocks, interrupts, GENET and RP1 Ethernet.
- [ ] Raspberry Pi 3B: `usb` host and LAN9514 Ethernet.
- [ ] Raspberry Pi Zero 2 W: Wi-Fi or USB Ethernet.
- [ ] ESP32 family bring-up.
- [ ] SD and raw flash drivers.
- [ ] Real-hardware DMA, cache-coherency, interrupt and reset tests.
- [ ] NUMA tuning on a large server.

Decision to close: first physical NICs.

---

## M1 review follow-ups (unscheduled)

Found in the post-M1 review (2026-12-07). Phases 4 to 6 were marked done although they
miss parts of the every-phase rules above (fuzzing of untrusted-input paths, standalone
benchmarks). The owner places these in a phase; until then they are open.

- [ ] Seed `net::stack_config::isn_secret` from platform entropy in both native
  compositions (today a fixed default, so ISNs are predictable), remove the default, and
  add an entropy source to the platform (RDSEED/RDRAND) and the Linux compositions
  (`getrandom`).
- [ ] mDNS: random 0 to 250 ms delay before the first probe (RFC 6762 section 8.1), from the
  same entropy source; DHCP xid from it too (today the clock).
- [ ] Fuzz targets with seed corpora: DNS message codec, DHCP message parser, Ethernet/IPv4/
  UDP/TCP header parsing through `net::stack` input, virtio used-ring handling.
- [ ] Benchmarks with recorded baselines: TCP segment path, `net::stack` receive/transmit,
  HTTP head parser and request round trip, virtio-net rx/tx (`uring/benchmarks` is empty).
- [ ] Simulated M1 composition: `examples/web-app` built against the simulator (stack,
  app, optionally the simulated virtio device), run in ctest with fixed seeds, loss and
  reordering, many clients and long virtual uptimes (DHCP renewals).

## Open decisions

Each is resolved by a decision record. The phase is the latest point at which it must be
closed; a first cut may be needed earlier.

| Decision | Close by |
|---|---|
| License, contribution policy, naming, release topology | 0 |
| Error-handling and exception policy | 0 |
| M1 architecture, QEMU machine and boot method | 0 |
| Feature composition: library split versus options versus policy templates; cost budgets | 0, revisited each phase |
| Shared buffer model | 1 |
| Native I/O API shape | 1 |
| Allocation API and heap topology | 1 (API), 7 (topology) |
| Coroutine ABI and frame policy | 1 (first cut), 2 (freestanding) |
| Timer architecture | 1 (interface), 2 (implementation) |
| Runtime scheduling | 2 (single core), 7 (multicore) |
| Platform abstraction | 3 (first cut), 8 (final) |
| Shared-state and reclamation policy | 7 |
| Locality policy | 7, revisited in 14 |
| Benchmark commitments | 7, once baselines exist |
| Standard-library compatibility for freestanding | 8 |
| Crypto provider contracts | 10 |
| Storage model | 12 |
| Deployment and operations | 12 |
| First physical NICs | 14 |

## Known risks

- **Scope.** This is many products. M1 is a narrow vertical slice through all of them, so
  the libraries on its path start as correct subsets; the risk is that they are declared
  finished there. Phases 7 and 9 exist to complete them.
- **M1 test networking.** QEMU's user-mode networking provides a DHCP server but does not
  carry multicast, so the mDNS part of the M1 test needs TAP or bridged networking and a
  DHCP server on the host side, likely inside a network namespace. The Linux TAP composition
  needs the same. On the development machine this works without root (checked 2026-12-06):
  `unshare -Urn` with a TAP device, a multicast route, dnsmasq as the DHCP server and QEMU
  with KVM. CI runners may still forbid unprivileged user namespaces; checked in phase 0 so
  it does not surface in phase 6.
- **mDNS beside a host responder.** The Linux sockets composition shares UDP port 5353 with
  any `avahi` or `systemd-resolved` already running, and two responders on one host can
  conflict over names. Tests run it in a network namespace; behavior on a developer's own
  machine needs a decision in phase 4.
- **A lowest-common-denominator I/O contract.** Fitting io_uring sockets and a native stack
  behind one stream and datagram contract could hide what each does best. The contract is
  capability-based so backend-specific features stay reachable, and phase 7 tests that by
  adding advanced io_uring features without changing the contract's core.
- **Single-core design leaking into the multicore one.** M1 is single core. Ownership and
  affinity contracts are still written in phases 1 and 2, and phase 7 must add multicore
  without changing the single-core profile.
- **Emulation is not hardware.** QEMU hides non-coherent DMA, real interrupt latency and
  device quirks. Assumptions are recorded when made and verified in phase 14.
- **Pay-for-use eroding as features arrive.** Mitigated by footprint and layout checks being
  CI gates from phase 0 rather than later audits.
- **From-scratch cryptography.** Nothing in phase 10 is production-ready until independently
  reviewed.
- **Unverified inputs.** Hardware details, standards lists and research leads in the proposal
  are starting points and must be verified before they become requirements.
