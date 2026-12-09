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
- [x] A compile-time hardware abstraction layer (`hal/`): every hardware-, hypervisor- or
      host-OS-specific implementation sits behind it, including `uring` and the Linux
      entropy source, the x86-64 UEFI platform, the drivers, and later the Raspberry Pi,
      RP2350, ESP32 and Hyper-V backends. Selection is static (concepts and composition,
      no virtual dispatch or runtime registry), so an unselected backend adds nothing.
      `uring` stays usable without the executor and HTTP without the native stack;
      `tools/check-deps` enforces that only `hal/` and the composition roots name
      hardware APIs. Decision 0025 (accepted). Done 2026-12-08: `hal/linux` (uring,
      random-linux, allocators-hosted, topology-linux) and `hal/virtio` moved; the
      `machine` kind; check-deps refuses `hosted`/`driver`/`machine` components outside
      `hal/` and OS or hardware headers or inline assembly in libraries (checked with a
      temporary `<unistd.h>` and `asm` in a portable header). `libraries/platform/machine`
      (0.1.0): `dma_mapper` (with a `coherent` trait), `mmio_mapper`, `interrupt_lines`
      (messages and sink registration), `console`, and the list of every HAL concept in
      its README; virtio's `net_device` and `pci_transport::probe` are constrained by them
      (and refuse a non-coherent mapper); the UEFI platform implements all four and the M1
      image uses them. `platforms/x86_64-uefi` split: `hal/x86_64` (CPU, paging, x2APIC,
      ISR, TSC, RDSEED/RDRAND, COM1, MMIO; its entropy instructions also run in a host
      test, which under ASan found a missing early-clobber in the RDRAND/RDSEED asm) and
      `hal/uefi` (tables, ExitBootServices, the memory map as functions with a host test
      and `memory_map_fuzz`, now refusing a range past 2^64, ConOut as a console); the
      platform is the composition root and keeps its public names. Every `kvm-x86_64`
      QEMU test and `m1_uefi` pass; the gates of `x86_64`, `uefi` and `x86_64-uefi` pass
      (a platform's gate now runs its QEMU tests). Adversarial review 2026-12-09 (see the
      review section below): overlapping map descriptors, the unbounded pre-exit resize,
      paging's GiB count wrapping, TSC truncation, `format(nullptr, 0)` and the check-deps
      bypasses fixed with tests; `partial: virtio never unmaps DMA; mmio_mapper's nullptr
      contract unhonoured` (phase 8's carried list).
- [x] Address-family-generic endpoints in the I/O concepts (`io/concepts.hpp` names
      `ipv4_endpoint` today, so IPv6 in phase 9 would change every backend): settled here,
      before the standalone releases fix the API. Done 2026-12-08 per decision 0026: the
      `io::endpoint` concept (address type, `address()`, `port()`, ordering, bounded
      `format`); `ipv4_endpoint` meets it with the same 8-byte layout; `datagram_info<E>`;
      listeners and datagram sockets take `endpoint_type` from the backend, which every
      backend and test double declares. The datagram contract runs unchanged over a second
      address family (IPv4-mapped IPv6 endpoints adapted onto the simulator,
      `simulation_contracts_test`); with the concept's `send_to` hard-coded to IPv4 that
      socket no longer satisfies it (checked).
- [x] `net::stack` split so that pay-for-use holds per protocol: a UDP-only composition
      links no TCP, one without reassembly or IGMP links neither (footprint gates).
      Done 2026-12-08: the core reaches TCP, reassembly and IGMP only through
      `stack::protocol_hooks`, a constant table `sized_stack<L>` picks from its limits
      (new `stack_limits::groups`); every build compiles with function sections and links
      with section GC. `netstack_udp_only` forbids their symbols in the example (no
      connection, reassembly or group slots), `netstack_all_protocols` requires them in
      `netstack_test`; with the hooks chosen regardless of the limits the first fails
      (checked). The example shows the behaviour left: ICMP protocol unreachable for
      TCP, fragments dropped and counted. What stays is data: the hooks pointer, the
      challenge-ACK limiter and TCP counters.
- [x] `telemetry` beyond one dump function: a registry-free, compile-time-composed
      counter and gauge model with a stable text format (the soak and `/stats` readers
      depend on it). Done 2026-12-08: `metric` with a kind, text format 1 (gauges marked,
      documented as stable), `report` composition and per-core `accumulate`; the web app
      marks its gauges and `tools/soak/summary.py` reads the marks instead of guessing
      from names. `telemetry_test` (gauge marking fails without it) and `m1_sim` `/stats`.

I/O writes, flushing and shutdown
- [x] Write options in the stream contract (`io/concepts.hpp`): none, `flush` and
      `flush_and_shutdown_write`. A flush writes buffered bytes to the downstream at once
      and flushes it in turn, down the stack (HTTP to TLS to TCP); shutting down writes
      follows the flush (FIN for TCP). Layers that buffer take the option on the last
      write so the final data and the shutdown leave together (fewer packets: TCP FIN on
      the last segment; TLS and QUIC extend this in phases 10 and 11). Implemented by the
      native TCP stream, `uring` (shutdown linked after the send) and the simulator, and
      covered by the stream contract suite. Done 2026-12-08 per decision 0027: three new
      contract cases (`write_options`, `shutdown_alone`, `owned_shutdown`) pass on all
      three backends, partial writes included; the TCP core puts a queued FIN on the last
      data segment (`tcp_test`, also after a loss) and `push()` overrides Nagle once;
      `netstack_test` counts one frame for data and FIN against two, and a flushed
      tinygram sent before any ACK; `uring_test` covers the linked shutdown with one free
      SQE, against a reset peer and abandoned in flight. Each was checked to fail with its
      mechanism removed. HTTP's use of the option is the prepared-headers item below.

HTTP (with the client)
- [x] Prepared header sets: one or more header fields validated and serialized once into
      a byte image that is sent by copying it (or used as the send buffer itself).
      Fully `constexpr`: a prepared set built at compile time is a static byte array.
      Done 2026-12-08 per decision 0028 (`vtr/http/prepared.hpp`): compile-time sets are
      exactly their bytes (`static_assert`ed in `http_prepared_test`); invalid and owned
      fields fail to compile (`http_prepared_refused_1` to `_4`, matched on prepare's
      diagnostic, `_0` the valid control) and are refused at run time with an error
      (each refusal tested; with the owned-field check removed the tests fail). The
      fields come from a lambda: the size must be a constant, which the decision's
      `prepare({{...}})` argument is not. The send-the-image-itself path is measured in
      the benchmark item below.
- [x] Prepared requests and responses: a request or status line bundled with a prepared
      header set, extendable per message with dynamic fields (for example a prepared
      `GET` with the authorization header appended per request) without re-validating
      the prepared part. Responses done 2026-12-08: `prepare_response<status>` and
      `response_fields::use()`, `add_field` after it, a status changed after it written
      anew, Server and Content-Type taken from the set, Content-Type left out without
      content (`http_test` "a prepared response ..."). Requests done 2026-12-09:
      `http::prepared_request` (line and request field set, Host from the set or given),
      per-request `add_field` after it, owned fields refused (`http_client_test` "a
      prepared request with per-request fields").
- [x] Request and response buffering: the start line and headers go to a send buffer with
      no I/O; content may be written through that buffer or as the caller's own buffers,
      owned (leases, sent without a copy) or borrowed (until the write completes). The
      first content write sends the buffered head with it in one I/O (one segment where
      it fits); an asynchronous `flush()` sends what is buffered at any time, even before
      the head is complete. Uses the write options above. Responses done 2026-12-08: a
      forwarded body leaves with its head in one send when they fit together, a streamed
      response's first owned buffer carries the head in its headroom, `write_borrowed`
      sends from the handler's memory, `flush()` passes `write_option::flush` down and a
      closing response's last send `flush_and_shutdown_write` (`http_test` counts sends
      per response through the simulator; each mechanism fails its test when removed).
      Requests done 2026-12-09: the client buffers the head and sends it with the first
      content (copied, owned with the head in its headroom, or borrowed), Content-Length
      when the body was buffered whole, chunked after an early flush (`http_client_test`
      "request bodies copied, chunked, owned and borrowed reach the server").
- [x] Benchmarks: prepared versus dynamic headers, buffered head plus body against
      separate writes (segments on the wire and req/s). Written 2026-12-08
      (`http_bench`: the sends per response are checked by each case); timings deferred
      while the machine is shared with another workload (the owner's note): they are on
      phase 8's carried list (decided 2026-12-09 under the owner's delegation).

Time
- [x] `ntp`: SNTP client and server (RFC 4330 behavior over the NTPv4 wire format,
      RFC 5905), with server-side rate limiting and KoD, fuzz target, simulated clock
      tests, and interop with chrony and ntpd in the network namespace lab. The full
      NTP work is phase 13. Done 2026-12-09 but for ntpd, which with the matrix and the
      timings moved to phase 8's carried list (Claude's decision under the owner's
      delegation for that session: ntpd needs a root install, chrony already covers both
      directions). Reviewed 2026-12-09: timer exhaustion (run() polled early, a query
      waited unbounded) and leap-second replies fixed with tests (`no_timer`). (`libraries/net/ntp`, 0.1.0, on the
      merged `ntp-math` branch's `timebase` as that branch proposed: exact TAI time,
      formats from its fixed-point pieces, eras by `unwrap`): client and server with
      rate limiting and RATE kisses, `ntp_packet_fuzz`, simulated-clock tests
      (`ntp_test`, 20 cases; the nonce check and 15 s floor each shown necessary), and
      chrony 4.5 interop both ways (`ntp_interop_chrony`).

- [x] `uring`: batching policy, multishot accept and receive, provided-buffer pools,
      registered buffers and zero-copy send, each capability-negotiated with correct
      fallbacks. Phase 6c measures these for the M1 compositions and adopts what pays;
      this item is whatever it left, plus what only multicore makes worthwhile. Done
      2026-12-09: zero-copy send built (`tcp_stream::set_zero_copy`, `IORING_OP_SEND_ZC`
      where probed, else ordinary sends; the slot completes with the notification; the
      stream contract passes with it, and with notifications ignored it fails on a stale
      completion), off by default because on loopback it measured about 120 times slower
      per 64 KiB owned send. Multicore's worthwhile part: the eventfd doorbell and
      `reuse_port` (above). Decided under the delegation: batching stays one enter per
      loop pass (documented); multishot and provided buffers stay out on 6c's numbers;
      registered buffers, zero copy over a NIC and MSG_RING against the eventfd go to
      phase 8's carried list as measurements for a quiet machine. Zero copy is `partial: a
      zero-copy send cannot be canceled while the peer does not read` (review 2026-12-09;
      README hazard; off by default; the fix is on phase 8's carried list).
- [x] One executor per core; bounded SPSC and MPSC cross-core queues; targeted wakeups.
      Done 2026-12-09 per decision 0029, hosted: `sync::spsc_ring`, `sync::mpsc_ring`,
      `sync::wake_flag` (`vtr/sync/rings.hpp`, included only by multicore compositions),
      `uring::doorbell`, `uring::tcp_options::reuse_port`,
      `topology::linux_sysfs::pin_this_thread`, and `examples/multicore-http` composing
      them (pinned executor per core, SO_REUSEPORT listeners, stop and counts by message).
      The M1 footprint gates forbid them in the single-core images; the executor itself is
      unchanged. Decided by Claude under the owner's delegation for this session: the
      native bring-up (APs, IPI doorbells) stays with phase 8's "Multicore startup on both
      architectures", where the second architecture's is built too. Review 2026-12-09: the
      doorbell's count is `rings()` (its comment had said the status); the example's pump
      backs off when a wait fails (`untested`: no failure injection for the doorbell);
      `untested: wake_flag's fences on real threads` (phase 8, with the AArch64 runs).
- [x] `topology`: hosted discovery of CPUs, caches and NUMA nodes, with a single-node
      fallback. Done 2026-12-08: `topology` (portable model, placement queries, fuzzed
      sysfs parsers) and `topology-linux` (sysfs discovery, tested over fake trees and on
      this machine). Native discovery (ACPI MADT/SRAT) comes with the multicore
      bring-up item.
- [x] Core-local allocator caches and batched remote-return of cross-core frees. Done
      2026-12-09: `core-cache` (`core_heaps`: per-core spans of one region, size classes
      16 B to 4 KiB without atomics, remote frees batched to the owner's mpsc ring,
      `flush`/`collect` at the idle point, a full ring deferring and never losing);
      `core_cache_test` in the gcc, ASan and TSan presets (four threads exchanging blocks,
      every byte back). Decided under the delegation: a library of its own (not in
      `allocators`), so single-core users do not depend on `sync`; spans do not rebalance
      (recorded hazard). Coroutine frames and pools on a multicore composition use it
      when a composition needs them (none of today's does). Review 2026-12-09: a remote
      free past a deferred full batch wrote out of bounds, and the documented teardown
      leaked a batch; batches are now lists through the freed blocks, teardown is rounds
      of flush and collect, both with failing-first tests.
- [x] HTTP: the client (x86-64 server-side fast paths, streaming bodies, trailers and
      retain/detach/forward landed in phase 6b; the AArch64 SIMD paths are in phase 8,
      with the architecture they need). Done 2026-12-09: `http::client` and
      `response_parser`; `http_client_test` runs it against the server (keep-alive reuse,
      every body kind) and against scripted servers: each framing of RFC 9112 6.3, 1xx
      skipped, responses that could be read two ways and malformed ones refused, bodies
      cut short, extra bytes ending reuse, a server that never answers (deadline), no
      buffer and a failing stream. An end of stream inside the head looped until this
      test found it. Fuzzed by `http_response_fuzz`. Not supported (README): pipelining,
      100-continue, redirects, pooling. Review 2026-12-09, fixed with failing-first
      tests: body bytes beyond a declared length were sent (request smuggling; the
      server's streamed responses likewise), response `add_field` took framing fields
      (splitting), chunked `finish()` failed on some sizes, long heads failed only at
      sending, no whole-response deadline, a status-line read past its end.
- [x] `examples/hosted-http-client`, and a reverse-proxy example that forwards body chunks
      without copying. Done 2026-12-09: both on io_uring, each with a hermetic
      `--self-test` run by ctest (`hosted_http_client_runs`: two requests on one
      connection; `reverse_proxy_runs`: a GET, a 100 KB upload and a 200 KB download
      through the proxy). The proxy forwards body pieces borrowed from the server's and
      the client's buffers (`write_borrowed`); small pieces are coalesced (one copy).
      Review 2026-12-09: a body cut short upstream is now cut short downstream
      (`response_stream::abort()`), fields named in Connection are dropped, a request
      with more fields than it can forward is refused. `partial: a HEAD response's
      Content-Length is not forwarded; only Content-Type of the response fields is`
      (phase 8's carried list).
- [x] Release each M1-path library standalone (packages, versioned changelogs). They
      meet the M1c definition ([milestones.md](../milestones.md#m1c-definition)) before
      release, and the reorganization and the multicore additions must keep it met:
      `tools/check.py gate` and `tools/compliance/compliance.py check` pass for each, and
      no README lists a known hazard the release notes do not. Done 2026-12-09: the 27
      M1-path components (libraries, HAL and the UEFI platform) at preview 0.4.0, each
      CHANGELOG entry naming every README hazard (`check_release.py` enforces it from
      0.4.0; the zero-copy hazard made a titled hazard to be named); packages installed
      and consumed by `tools/ci.sh packages`; the M2 definition written in
      [milestones.md](../milestones.md#m2-definition). Phase 7's new libraries (`ntp`,
      `core-cache`, `topology`, `timebase` ...) stay experimental 0.1.0.
- [x] Multicore stress tests; model checking of wakeup registration and the queues.
      Done 2026-12-09: `sync_rings_test` runs the real ring and wake-flag code under an
      in-tree interleaving checker (`libraries/core/sync/tests/model.hpp`; every schedule
      with up to 3 preemptions, sequentially consistent; it finds a missing full check, a
      racy mpsc claim and a lost wakeup), then threads at volume (a million values spsc,
      four producers mpsc) under TSan, which flags a relaxed publication. The
      `multicore_http` self test (4 cores, 4 client threads, 400 requests) runs in the
      gcc, ASan and TSan presets; TSan found a doorbell close racing a producer's ring at
      teardown, fixed by counting producers out first (the doorbell header's rule).
      Decided under the delegation: a preemption-bounded checker written here rather than a
      third-party one (no decision record needed); weak-memory model checking is not done
      (TSan on x86-64 now, AArch64 runs in phase 8). Review 2026-12-09: the checker ran
      the plain code after an atomic in the same step, so publishing before writing the
      value passed; it now schedules after each atomic too, and the review's mutant of
      both rings fails it.
- [x] Choose comparison systems and workloads, record baselines, and publish benchmarks
      against tuned alternatives with equivalent semantics. Done 2026-12-09 as far as a
      shared machine allows: decision 0030's systems and workloads, harnesses in
      `benchmarks/compare/` (parser against picohttpparser and llhttp at pinned
      revisions; server against an in-tree epoll floor and nginx when installed; TAP
      against kernel sockets through `tools/perf/ab.py`), smoke-run, and
      `research/benchmarks/m2.md` with the method and the preliminary observations,
      including where vtr loses (the parser, to both). Decided under the delegation: the
      published baselines (medians of 5 on a quiet machine, nginx installed) and
      profiling the parser move to phase 8's carried list.

Adversarial review (2026-12-09): four fresh-context reviews of what the phase added (I/O
and TCP and uring; HTTP; multicore, core-cache and NTP; telemetry, topology and the HAL),
each reading the code in full and proving findings with repros. Confirmed and fixed, each
with a test that fails without the fix: HTTP request smuggling and response splitting,
three more HTTP framing bugs and two client limits, a core-cache out-of-bounds write and
teardown leak, ntp's timer-exhaustion and leap-second faults, the model checker's blind
spot, overlapping memory-map descriptors, an unbounded firmware loop, paging and TSC
arithmetic at the limits, the console's null buffer, and 11 of 11 check-deps bypasses.
The I/O review found the FIN, write-option and protocol-hook work sound. Not fixed here
and carried to phase 8 (decided by Claude under the owner's delegation: open items go to
the next wave): the zero-copy cancellation hazard (opt-in), the reverse proxy's HEAD
length and response fields, and the hazards and plausible findings listed there.

Decisions to close: multicore scheduling; shared-state and reclamation policy; locality
policy (first cut); heap topology; benchmark commitments; repository areas and the
compile-time HAL boundary; write options (flush, shutdown) in the I/O contract; prepared
header representation.

Exit criteria: M2 reached; the single-core and M1 profiles did not grow; every item
meets [rules.md](../rules.md#what-implemented-means) (each with its failure-path tests); the `adversarial-review` skill has been run in a fresh session over
what the phase added and changed, with nothing open that the owner has not deferred; and
the owner declares the phase done. Phase 7 does not start before M1c is declared.
