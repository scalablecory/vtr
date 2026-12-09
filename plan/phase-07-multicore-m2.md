# Phase 7: Multicore and standalone releases (M2)

Goal: add scale, and finish the M1-path libraries as products in their own right.

Libraries: `topology` (hosted provider); multicore additions to `executor`, `sync` and
`allocators`; advanced `uring` features; `ntp` (SNTP).

Carried from phase 6c (the M1c adversarial review's open findings, resolved in this wave)
- [x] HTTP: the over-capacity 503 can arrive as a reset. The accept loop writes it and
      closes at once; with the request already received the close resets the
      connection (RFC 9293 3.10.4). Fix: a bounded lingering close per rejection that
      does not stall accepting (a frame and a buffer under overload, or a shared
      drainer), with a test where the request arrives before the 503 and the client
      reads the 503 and a FIN, not a reset. Done 2026-12-08:
      `server_config::lingering_rejections` (default 0; the web app 2, in its frame and
      timer budgets) closes that many at once in a task each, the 503 then the request
      drained; past it, the inline close stays (README hazard). `http_test` "a rejected
      connection whose request arrived is closed gracefully" (the request is read before
      close, after a shutdown) and "without lingering rejections the 503 is written and
      closed at once" (it is not, the old behaviour).
- [x] Web-app test builds: the discard and chargen sessions get idle and progress
      timeouts, with tests of a client that connects and goes silent. Done 2026-12-08:
      each read or write is bounded by `bulk_idle_timeout` (30 s, one timer per session
      in the app's budget), counted in `bulk_timeouts`. `m1_sim_bulk_idle` ("a silent
      discard client …", "a chargen client that stops reading …") fails without it.
- [x] uring: `fd_handle::close` calls `cancel_fd` then `::close`; if the cancel-by-fd SQE
      stays unsubmitted (EAGAIN or EBUSY on enter), the kernel resolves the descriptor
      number later, possibly to a new socket, and the old socket's operations are never
      cancelled (its slot leaks). Fall back to per-slot cancels by `user_data`; test with
      an enter hook that fails once plus descriptor reuse. Done 2026-12-08: `cancel_fd`
      cancels each of the descriptor's operations by its key (deferred when the SQ is
      full), never by number. `uring_test` "close cancels its own operations even when
      the descriptor is reused" fails without it (the old receive stays live, the pool
      leaks).
- [x] UEFI platform: `map_mmio` returns early for a GiB already mapped write-back (GiB
      0-2 and RAM), so an MMIO BAR there (OVMF's 32-bit PCI window starts at 2 GiB)
      relies on the firmware's MTRRs to be uncached. Map MMIO uncached at page
      granularity, with a test of the page attributes. Done 2026-12-08: inside a
      write-back GiB the range gets uncached 4 KiB pages; `mmio_qemu` checks the range
      and its neighbours (fails without it: "range 0 0").
- [x] UEFI platform: after a failed ExitBootServices the retry path calls
      `FreePool`/`AllocatePool`, which UEFI 2.10 7.4 does not allow (only
      `GetMemoryMap` and `ExitBootServices`). Size the map buffer with slack up front so
      the retry needs no pool call. Done 2026-12-08: the retry is `exit_boot.hpp`, a
      template over the firmware calls; 32 descriptors of room, no pool call after a
      failure (a map that outgrows the room then is a panic). Host test
      `exit_boot_test` with a fake firmware fails without it.

Organization (first, before the standalone releases fix package names and paths)
- [x] Group `libraries/` into sub-areas (for example `core/` for buffers, pools,
      allocators, coro, sync, time and telemetry; `io/` for async-io and the executor;
      `net/` for ethernet, ip, udp, tcp, netstack, dhcp, mdns and http; `time/` for NTP),
      with target names, include paths, the dependency rules and the docs moved with them.
      Done 2026-12-08 per decision 0024: `core`, `io`, `net`, `hosted`, `platform` (`hosted`
      then moved to `hal/linux` by decision 0025); only
      directories moved (target names and include paths are settled with the release
      item, as 0024 records). CMake, check.py, ci.sh, coverage and the skills find
      libraries by area; check-deps refuses a library outside an area or a hosted one
      outside `hosted/`. NTP has no directory yet; its area is set when it lands.
- [ ] A compile-time hardware abstraction layer (`hal/`): every hardware-, hypervisor- or
      host-OS-specific implementation sits behind it, including `uring` and the Linux
      entropy source, the x86-64 UEFI platform, the drivers, and later the Raspberry Pi,
      RP2350, ESP32 and Hyper-V backends. Selection is static (concepts and composition,
      no virtual dispatch or runtime registry), so an unselected backend adds nothing.
      `uring` stays usable without the executor and HTTP without the native stack;
      `tools/check-deps` enforces that only `hal/` and the composition roots name
      hardware APIs. Decision 0025 (accepted). Partial 2026-12-08: `hal/linux` (uring,
      random-linux, allocators-hosted, topology-linux) and `hal/virtio` moved; the
      `machine` kind; check-deps refuses `hosted`/`driver`/`machine` components outside
      `hal/` and OS or hardware headers or inline assembly in libraries (checked with a
      temporary `<unistd.h>` and `asm` in a portable header). `libraries/platform/machine`
      (0.1.0): `dma_mapper` (with a `coherent` trait), `mmio_mapper`, `interrupt_lines`
      (messages and sink registration), `console`, and the list of every HAL concept in its README; virtio's `net_device`
      and `pci_transport::probe` are constrained by them (and refuse a non-coherent
      mapper); the UEFI platform implements all four and the M1 image uses them. Open:
      `platforms/x86_64-uefi` split into `hal/x86_64` and `hal/uefi`.
- [ ] Address-family-generic endpoints in the I/O concepts (`io/concepts.hpp` names
      `ipv4_endpoint` today, so IPv6 in phase 9 would change every backend): settled here,
      before the standalone releases fix the API.
- [ ] `net::stack` split so that pay-for-use holds per protocol: a UDP-only composition
      links no TCP, one without reassembly or IGMP links neither (footprint gates).
- [x] `telemetry` beyond one dump function: a registry-free, compile-time-composed
      counter and gauge model with a stable text format (the soak and `/stats` readers
      depend on it). Done 2026-12-08: `metric` with a kind, text format 1 (gauges marked,
      documented as stable), `report` composition and per-core `accumulate`; the web app
      marks its gauges and `tools/soak/summary.py` reads the marks instead of guessing
      from names. `telemetry_test` (gauge marking fails without it) and `m1_sim` `/stats`.

I/O writes, flushing and shutdown
- [ ] Write options in the stream contract (`io/concepts.hpp`): none, `flush` and
      `flush_and_shutdown_write`. A flush writes buffered bytes to the downstream at once
      and flushes it in turn, down the stack (HTTP to TLS to TCP); shutting down writes
      follows the flush (FIN for TCP). Layers that buffer take the option on the last
      write so the final data and the shutdown leave together (fewer packets: TCP FIN on
      the last segment; TLS and QUIC extend this in phases 10 and 11). Implemented by the
      native TCP stream, `uring` (shutdown linked after the send) and the simulator, and
      covered by the stream contract suite.

HTTP (with the client)
- [ ] Prepared header sets: one or more header fields validated and serialized once into
      a byte image that is sent by copying it (or used as the send buffer itself).
      Fully `constexpr`: a prepared set built at compile time is a static byte array.
- [ ] Prepared requests and responses: a request or status line bundled with a prepared
      header set, extendable per message with dynamic fields (for example a prepared
      `GET` with the authorization header appended per request) without re-validating
      the prepared part.
- [ ] Request and response buffering: the start line and headers go to a send buffer with
      no I/O; content may be written through that buffer or as the caller's own buffers,
      owned (leases, sent without a copy) or borrowed (until the write completes). The
      first content write sends the buffered head with it in one I/O (one segment where
      it fits); an asynchronous `flush()` sends what is buffered at any time, even before
      the head is complete. Uses the write options above.
- [ ] Benchmarks: prepared versus dynamic headers, buffered head plus body against
      separate writes (segments on the wire and req/s).

Time
- [ ] `ntp`: SNTP client and server (RFC 4330 behavior over the NTPv4 wire format,
      RFC 5905), with server-side rate limiting and KoD, fuzz target, simulated clock
      tests, and interop with chrony and ntpd in the network namespace lab. The full
      NTP work is phase 13.
- [ ] `wide`: `UInt<Bits>` and `Int<Bits>` multi-precision integers with the target's
      best limb (64-bit with 128-bit products, else 32-bit) and division without
      compiler-rt (owner's direction, 2026-12-08; decision 0031, proposed). Partial
      2026-12-08: implemented, tested on both limb sizes and benchmarked; adversarial
      review not yet run.
- [ ] `stability`: exact integer time-stability statistics for NTP, PTP, GNSS and
      oscillators (owner's direction, 2026-12-08; decision 0031, proposed): streaming
      ADEV, MDEV, HDEV, TDEV, PDEV, MTIE, TIE rms, GCODEV and DAVAR; batch TOTDEV, MTOTDEV,
      HTOTDEV, TTOTDEV, Theo1, TheoBR and TheoH; holdover simulation (error at T + h
      after a reference loss at T). In the new `time/` library area. Partial 2026-12-08:
      every estimator equals an independent exact reference (`tests/reference.py`);
      gaps: no telemetry export, no composition uses it yet, no bias corrections or
      confidence intervals, adversarial review not yet run. Phase 13's statistics item
      builds on it.

- [ ] `uring`: batching policy, multishot accept and receive, provided-buffer pools,
      registered buffers and zero-copy send, each capability-negotiated with correct
      fallbacks. Phase 6c measures these for the M1 compositions and adopts what pays;
      this item is whatever it left, plus what only multicore makes worthwhile.
- [ ] One executor per core; bounded SPSC and MPSC cross-core queues; targeted wakeups.
- [x] `topology`: hosted discovery of CPUs, caches and NUMA nodes, with a single-node
      fallback. Done 2026-12-08: `topology` (portable model, placement queries, fuzzed
      sysfs parsers) and `topology-linux` (sysfs discovery, tested over fake trees and on
      this machine). Native discovery (ACPI MADT/SRAT) comes with the multicore
      bring-up item.
- [ ] Core-local allocator caches and batched remote-return of cross-core frees.
- [ ] HTTP: the client (x86-64 server-side fast paths, streaming bodies, trailers and
      retain/detach/forward landed in phase 6b; the AArch64 SIMD paths are in phase 8,
      with the architecture they need).
- [ ] `examples/hosted-http-client`, and a reverse-proxy example that forwards body chunks
      without copying.
- [ ] Release each M1-path library standalone (packages, versioned changelogs). They
      meet the M1c definition ([milestones.md](milestones.md#m1c-definition)) before
      release, and the reorganization and the multicore additions must keep it met:
      `tools/check.py gate` and `tools/compliance/compliance.py check` pass for each, and
      no README lists a known hazard the release notes do not.
- [ ] Multicore stress tests; model checking of wakeup registration and the queues.
- [ ] Choose comparison systems and workloads, record baselines, and publish benchmarks
      against tuned alternatives with equivalent semantics.

Decisions to close: multicore scheduling; shared-state and reclamation policy; locality
policy (first cut); heap topology; benchmark commitments; repository areas and the
compile-time HAL boundary; write options (flush, shutdown) in the I/O contract; prepared
header representation.

Exit criteria: M2 reached; the single-core and M1 profiles did not grow; every item
meets [rules.md](rules.md#what-implemented-means) (each with its failure-path tests); the `adversarial-review` skill has been run in a fresh session over
what the phase added and changed, with nothing open that the owner has not deferred; and
the owner declares the phase done. Phase 7 does not start before M1c is declared.
