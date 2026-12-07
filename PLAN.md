# Plan

This is the working roadmap for vtr. It is derived from the draft architecture proposal
(December 2026), which is itself not final: phase order, library names and scope are expected
to change as research and prototypes come in. Update this file when they do.

Last updated: 2026-12-07 (phase 6b and milestone M1b added from the post-M1 review)

## Status

| Phase | Deliverable | Needs | Status |
|---|---|---|---|
| 0 | Foundations: decisions, process, build and QEMU test scaffolding | Host | Done |
| 1 | Buffers, allocation interfaces, I/O contracts, time, simulation | Host | Done |
| 2 | Cooperative executor, async synchronization and io_uring backend, single core | Host | Done |
| 3 | Native boot on QEMU | QEMU | Done |
| 4 | IPv4 network cores: Ethernet, ARP, IPv4, UDP, TCP, DHCPv4, mDNS | Host | Done |
| 5 | HTTP/1.1 | Host | Done (streaming bodies and retain/detach/forward carried into phase 6b) |
| 6 | VirtIO-net and the web application on QEMU and on Linux (**M1**) | Host, QEMU | Done |
| 6b | M1 completion: release criteria, review findings, performance (**M1b**) | Host, QEMU | Not started |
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
- Phase 6b comes next and before everything else: later phases build on the M1-path
  libraries, so those are finished first instead of carried forward as subsets.
- After M1b, phases 7 to 12 can be reordered by interest.

## Milestones

| Milestone | Reached when | Phase |
|---|---|---|
| **M1: One web application, no OS and Linux** | See below. | 6 |
| **M1b: M1, complete** | The M1 application and every library on its path meet the release criteria for their M1 scope: requirement-level standards compliance, fuzzed and benchmarked, a simulated composition, interoperability and soak tested, entropy-seeded. See below. | 6b |
| M2: Scale and standalone releases | Executors run one per core with bounded cross-core messaging; the HTTP/1.1 client exists; the M1-path libraries are released standalone with published benchmarks against tuned alternatives. | 7 |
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

### M1b definition

M1 proved the slice works. M1b makes it complete: the same application and scope (IPv4,
DHCPv4, mDNS host name, HTTP/1.1 server, three compositions, single core), with every
library on its path finished to the release criteria for that scope instead of a tested
subset. It comes from the post-M1 review (2026-12-07), which found that phases 4 to 6 were
marked done while missing parts of the every-phase rules (fuzzing, benchmarks), with a
predictable TCP ISN secret, without a simulated composition, and with performance
claimed but never measured.

M1b is reached when all of these hold, each checked by a test or a recorded measurement:

1. **Release criteria.** Every M1-path library (`core` through `telemetry`, `virtio`,
   `uring`, the platform) meets the every-phase rules below, and `tools/check-release`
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
7. **Soak.** The bootable composition runs 24 hours under continuous mixed load with lease
   renewals, with constant memory and no errors (run on demand and before M1b is declared,
   not in every CI run).
8. **Performance measured and acted on.** Benchmarks exist for every hot path, end-to-end
   throughput and latency of all three compositions are measured against the Linux kernel
   stack on the same machine, the targets set from those baselines in a decision record are
   met, and each performance change landed with before and after numbers.
9. **Pay-for-use held.** The M1 footprint gates still pass, and each new feature in this
   phase (Nagle, delayed ACK, offloads, reassembly, streaming bodies) is either free when
   unselected or its cost is stated in a decision record.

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
experimental. Libraries on the M1 path were built to a correct, tested subset first; phase
6b (M1b) finishes them to these rules for the M1 scope, and phase 9 and later extend that
scope. A phase is not marked done while any of these rules is unmet for a library it
delivers; an exception needs the owner's approval and is recorded in the status table.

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
      (Done except streaming bodies, carried into phase 6b: bodies must fit the connection
      buffer.)
- [ ] Zero-copy header and body access with explicit borrow, retain, detach and forward
      operations, and retention budgets that charge backing capacity. (Borrow only so far;
      the rest is carried into phase 6b.)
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

## Phase 6b: M1 completion (M1b)

Goal: finish every library on the M1 path to the release criteria for the M1 scope, close
the post-M1 review findings, and measure and improve performance, without widening the
scope (no IPv6, TLS, multicore or HTTP client). Exit criteria are the M1b definition above.
Work items are grouped by theme; the order inside a group is the suggested order.

Gates and tooling
- [ ] `tools/check-release`: reads the build manifest and fails a library that lacks a
      standalone build, tests, a benchmark target, a fuzz target (where its README declares
      untrusted input), a standalone example, the README sections (status, ownership,
      not supported, verification) or a footprint gate. Runs in CI.
- [ ] Code coverage for the M1-path libraries (`llvm-cov` over the linux-clang tests and
      fuzz corpora), reported per library; uncovered error paths get tests or a reason.
- [ ] CI runs `tools/check.py lint` on changed files for every push, and a scheduled job
      runs the long fuzz campaign, the simulated soak and the impairment matrix.
- [ ] Decision record for M1b scope: what was pulled forward from phases 7 and 9, what
      stays deferred and why (supersedes the policy parts of decision 0019 it changes).

Entropy and secrets
- [ ] `random` (portable contract plus implementations): RDSEED with RDRAND fallback and
      health checks on x86-64 bare metal, `getrandom` on Linux, a seeded generator in the
      simulator; one contract suite for all three. Decision record.
- [ ] Keyed PRF for TCP ISNs (RFC 6528), SipHash-2-4 in `core` or `random`, also used to
      key connection and neighbor table hashing; closes the decision 0019 deviation.
- [ ] Every secret and seed from the entropy source, with no config default: ISN key,
      DHCP xid, DHCP retransmission jitter, mDNS probe delay and tie-break data, ephemeral
      port selection (RFC 6056).

Network stack completeness (the M1 subset, to requirement level)
- [ ] IPv4 fragment reassembly with bounded memory, a per-datagram timeout and
      overlap rejection (RFC 1122 3.3.2 requires reassembly; RFC 5722-style handling of
      overlaps); replaces drop-and-count.
- [ ] ICMP: generate port unreachable for UDP and protocol unreachable, rate-limited;
      deliver received ICMP errors to UDP and TCP (soft errors, RFC 1122 4.2.3.9; RFC 5927
      checks against forged errors).
- [ ] IGMPv2 leave on group exit; ongoing address defense after configuration (RFC 5227
      section 2.4).
- [ ] IPv4 options: parse and validate, ignore unknown ones correctly, never forward.
- [ ] TCP: Nagle and delayed ACK as the default with per-socket opt-out (RFC 1122
      4.2.3.2 and 4.2.3.4), window scaling (RFC 7323; the 64 KiB window caps throughput),
      challenge ACK rate limiting (RFC 5961 section 7), urgent data handled per RFC 9293
      (passed inline or rejected, not silently dropped), keep-alive, a SYN backlog policy
      under flood (bounded, with SYN cookies or explicit drop, decided by record).
- [ ] DHCPv4: option overload (52), RELEASE on orderly shutdown, INIT-REBOOT when the
      composition supplies lease storage (the TAP build; the image keeps the lease across
      link loss only), a link-down and link-up path that re-verifies the lease.
- [ ] mDNS: random initial probe delay (RFC 6762 8.1), goodbye packets on shutdown and
      rename (10.1), NSEC negative answers for AAAA and other types we do not have (6.1),
      conflict detection after probing (9), probe and rename under simultaneous-start tests.
- [ ] Compliance matrices for RFC 791, 792, 826, 1112/2236, 1122, 768, 9293, 6298, 5681,
      6582, 5961, 6528, 7323, 5227, 2131, 2132, 1035, 6762, 9110 and 9112 (M1 subset), each
      requirement mapped to code and a test, in `research/protocols/compliance/`.

HTTP (pulled from phases 5 and 7)
- [ ] Streaming request and response bodies with backpressure, so bodies need not fit the
      connection buffer.
- [ ] Retain, detach and forward on borrowed views, with retention budgets that charge
      backing capacity.
- [ ] Trailers exposed to handlers; `Date` omitted by design on clockless compositions
      (RFC 9110 6.6.1) and sent where a wall clock exists.
- [ ] SIMD fast paths for the head parser on x86-64, with the portable path kept and both
      fuzzed differentially.

virtio and platform
- [ ] virtio-net event index (VIRTIO_F_EVENT_IDX) and checksum offload in both directions
      (VIRTIO_NET_F_CSUM, GUEST_CSUM), negotiated, with the software path kept.
- [ ] Driver and stack link-state handling (VIRTIO_NET_F_STATUS): carrier loss and return
      reach DHCP.
- [ ] Per-poll work proportional to events, not to slot counts (interrupt waiters,
      stack timers and connection tables), checked by a benchmark that scales slots.

Testing
- [ ] Simulated M1 composition: `examples/web-app` against the simulator (native stack,
      simulated virtio device, simulated DHCP server and clients), in ctest, meeting item 4
      of the M1b definition.
- [ ] Integration tests now missing in the simulator: HTTP over the native TCP, virtio
      device feeding the stack, DHCP and mDNS through link flaps.
- [ ] Fuzz targets with seed corpora: DNS codec, DHCP parser, ARP, Ethernet/IPv4/ICMP/UDP
      through stack input, a stateful TCP target (segment sequences against one
      connection), the virtio used ring, the chunked decoder alone; campaign results
      recorded.
- [ ] Interoperability: a second DHCP server (Kea or BusyBox udhcpd), a second mDNS
      resolver (Avahi or systemd-resolved, inside the namespace), HTTP load generators
      (`wrk` or `h2load` in HTTP/1.1 mode, `ab`), the Linux TCP peer with SACK, timestamps and
      ECN toggled.
- [ ] Impairment matrix with `tc netem` in the namespace for the TAP and QEMU compositions.
- [ ] Resource exhaustion: more clients than slots, pools empty, slowloris at scale, SYN
      flood; the composition degrades by refusing work and recovers afterwards.
- [ ] 24-hour soak of the bootable composition (item 7 of the M1b definition), with
      telemetry snapshots compared at start and end.

Performance
- [ ] Benchmarks with recorded baselines: TCP segment input and output, `net::stack`
      receive and transmit per packet, ARP and connection lookup, HTTP head parser and
      in-memory request round trip, DNS codec, virtio rx and tx, `uring` submission and
      completion (`uring/benchmarks` is empty today).
- [ ] End-to-end measurements for all three compositions: requests per second and latency
      percentiles under concurrency, bulk TCP throughput, boot-to-ready time; the Linux
      kernel stack on the same machine is the reference.
- [ ] Decision record setting the M1b performance targets from those baselines (first
      cut of the benchmark commitments decision).
- [ ] TCP send and receive without the ring copy where the consumer can take buffer
      slices (owned leases through the stream contract), measured.
- [ ] Profile-guided fixes until the targets are met; each with before and after numbers
      in its commit.

Observability
- [ ] Counters for every M1-path library (drops by reason, retransmissions, timeouts,
      pool high-water marks) through `telemetry`, asserted in tests and dumped by all three
      compositions; an optional `/stats` route in the web app.

Documentation
- [ ] Standards register, READMEs and decision records updated for everything above;
      status of each M1-path library raised from experimental where it meets the criteria.

Stays deferred, with reasons recorded in the M1b decision record: IPv6 and everything in
phase 9 not named above (SACK, timestamps, ECN, RACK/TLP, CUBIC, pacing, PMTU discovery,
DNS-SD, multiqueue); DHCP INFORM (no static configuration in M1); legacy and packed
virtqueues; TLS; multicore; the HTTP client; real hardware (phases 13 and 14).

Exit criteria: M1b reached.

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
- [ ] HTTP: the client, and SIMD fast paths for AArch64 (x86-64 server-side fast paths,
      streaming bodies, trailers and retain/detach/forward land in phase 6b).
- [ ] `examples/hosted-http-client`, and a reverse-proxy example that forwards body chunks
      without copying.
- [ ] Release each M1-path library standalone (packages, versioned changelogs); they meet
      the release criteria from phase 6b, and the multicore additions must keep them met.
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
- [ ] TCP: SACK, timestamps, ECN, RACK/TLP, CUBIC, pacing (window scaling, Nagle, delayed
      ACK and the SYN backlog policy land in phase 6b).
- [ ] IPv4 PMTU discovery (fragment reassembly lands in phase 6b).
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
| M1b scope: what is pulled forward, what stays deferred | 6b |
| Entropy source and keyed hashing | 6b |
| Benchmark commitments | 6b (M1 targets), 7 (comparisons) |
| Standard-library compatibility for freestanding | 8 |
| Crypto provider contracts | 10 |
| Storage model | 12 |
| Deployment and operations | 12 |
| First physical NICs | 14 |

## Known risks

- **Scope.** This is many products. M1 is a narrow vertical slice through all of them, so
  the libraries on its path start as correct subsets; the risk is that they are declared
  finished there. This happened once: phases 4 to 6 were marked done without fuzzing or
  benchmarks. Phase 6b completes them for the M1 scope, `tools/check-release` makes the
  mechanical criteria a CI gate, and phases 7 and 9 extend the scope.
- **Phase 6b growing without end.** It is the M1 scope finished, not new scope; anything
  outside the M1b definition goes to a later phase. Performance work stops at the targets
  in its decision record.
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
