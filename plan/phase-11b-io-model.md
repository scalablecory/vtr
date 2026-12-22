# Phase 11b: One I/O model, its prototype and verdict (M5)

Since 2026-12-17, when the phases were aligned with the milestones, this phase holds what
hello-web (M5) takes from it: the prototype, its verdict and the contract's adoption
across the simulator, `uring` and the native stack before phase 11's HTTP/3, and IPv6
on the hosted sockets. Buffer rings on by default, multishot receive and "Later"
moved to 12h (M6). This follows the owner's 2026-12-17 ordering recorded in
[the milestone definitions](milestones.md) and "The contract, before HTTP/3" below.

From the gap review (`plan/reviews/2026-12-11-gaps/`, files 03 to 08). Placed by Claude
under the delegation, 2026-12-11. Split on 2026-12-13 (the owner): the epoll backend is
[phase 11c](phase-11c-io-backends.md), the Windows backends 13g (since 2026-12-17).

The owner's direction (2026-12-11):
- buffer rings in the io_uring backend are required;
- more backends are wanted (phase 11c);
- the I/O concepts must be general enough that what is built on them is "built in just
  one way", at maximum performance, paying only for what is used.

The prototype proposals (decisions 0053 and 0054; file 07's parsing kernels) were judged
on their measured evidence. Decision 0119 records the resulting contract and explicit
remaining implementation obligations; it does not adopt the frozen prototype.

Order (the owner, 2026-12-13; it was placed after phase 11 before): the prototype and
its verdict come before phase 11's HTTP/3 and connection pool, so that those are written
once, on the contract that stands. Phase 10's TLS adapter and phase 11's HTTP/2 and QUIC
are already written against the current contract. They move by adapter first, then
natively.

Moved forward (the owner, 2026-12-14; `plan/reviews/2026-12-14-plan-reorganization.md`,
question 3): the prototype and verdict are the showcase lane's h3 step (`PLAN.md`,
"Ordering"), their measurements taken in the machine's quiet windows. "IPv6 on the
hosted sockets" goes earlier still, for 12g's (e): it does not wait for the verdict.

## The prototype

Current verdict (2026-12-20, decided by Codex under the active M5 delegation):
decision 0119 retains general byte_stream and current local-token io::stream APIs,
including binding borrowed WRITE behavior. It rejects the measured tokenless default
replacement, adjacent/parser/slop adoption and tested universal counted-table
representation. Existing optional READ behavior is retained, not accepted as a default
replacement. Historical experiment entries below retain their evidence and limitations;
off-main source-adoption requests are resolved by rejection, not by implementation.

Historical continuation scope (2026-12-19, decided by Codex under the active M5 delegation):
`codex/m5-native-http` evaluates the owner's 2026-12-16 stream-level cancellation
direction (tokenless operations and `cancel_link`) using main's newer arenas and
implementation base. The experiment was evaluated and rejected for adoption by decision
0119; frozen sources remain off main. Current local-token APIs and append helper stay.
The resolution is recorded in [decisions and risks](decisions-and-risks.md).

On its own ad-hoc branch, measured against main with `tools/perf/ab.py` on a quiet
machine. The steps are file 08's, "The I/O prototype".

- [x] The `stream` concept, `io::reader`, `io::send_ring`, and adapters to and from
      `byte_stream` in `async-io`, beside `byte_stream`. The simulator's contract-native
      stream (`sim::exchange_stream`) is built on them. The contract suite is rewritten
      (`testing/stream_exchange_contract.hpp`), including "no byte touched after
      completion" and "an abandoned operation panics". It passes natively, and through
      the adapter on `sim::stream`; the old suite passes through the other adapter. The
      write-up is `plan/reviews/2026-12-11-gaps/10-prototype.md`.
  - [x] `byte_stream_as_stream` completes a read with `no_buffer_space` when its source
        is empty: that is the rule under decision 0124 (exhaustion is answered at once),
        not a gap; decision 0053's wait for a buffer is superseded.
  - [ ] The default carry `io::reader` window is at most one source buffer:
        `need()` and `until()` refuse more
        with `invalid_argument`. The direction that arenas grow beyond their buffer
        through the heap is not built into the reader.
    - [x] A caller-supplied bounded append window (2026-12-19), compatible with
      main's token/outcome contract. It retains storage across consume/take, joins
      held remainders without an extra read, and bounds need/until by supplied
      capacity. `async_io_test` passes 76 cases on GCC, Clang and ASan; simulation's
      existing reader caller passes 20 cases on GCC and Clang. The async-io gate
      passes all steps, including its five freestanding link probes. Closing
      mutations: 87 built, 46 clean baseline oracles, 84 killed and three existing
      expected survivors; all four new append mutants killed, none invalid.
      No production image instantiates the reader; no opt-in image footprint claim.
      No runtime members were added to the default carry reader.
      - [ ] Optional direct `read_into` and automatic arena growth remain open;
        caller-supplied bounded storage does not implement either.
  - [ ] `io::send_ring` has one producer; several writers (a hole listed below) are not
        handled.
  - [x] Completed unawaited terminal operations may be dropped (decision 0119 item 5):
        successful read data is discarded and its lease released. Pending operations
        and completed-but-unresumed coroutine guards remain.
    - [x] Prove successful data-drop/release/reader reuse with queued successful data:
      queue-stream regression plus the shared selected adapter suite over actual
      Linux/native/sim byte streams, each with fixed and paged sources. Pending and
      completed-but-unresumed guards remain. See [source wait proof](adhoc/m5-source-wait-cost.md).
  - [x] Correct the current-main adapter paths corresponding to PRV-01 and PRV-04 from the
        [fresh prototype review](reviews/2026-12-20-m5-prototype.md): retain the
        shutdown adapter's native operation through terminal completion; define
        shutdown failure observation; cover an issued pending read dropped before
        awaiting. Stable state retains native handles/awaiters through close, abort,
        moves and destruction; shutdown failures have consume-once observation with
        native-terminal precedence and retained input. The pending-read regression
        failed on main before its guard repair. GCC/Clang/ASan pass 88 ordinary cases
        and 2 isolated allocation cases; simulation's 20 cases and HTTP interop pass.
        The complete async-io gate passes. Evidence and selected correction costs:
        [repair results](adhoc/m5-adapter-repair-results.md). Completed-read policy is
        decided above; successful-drop verification remains open.
    - [x] Conditional off-main terminal-ownership/pending-read carry-over is inapplicable:
      decision 0119 imports no frozen adapters; repaired current-main source stays.
- [x] A `parse` library (`libraries/core/parse`: kernel helpers, the seam iterator,
      `run_segments`, `check_splits`) with the HTTP/1.1 request head as a kernel
      (`http::request_parser`, beside `head_parser`; no coroutine kernel, as the owner
      decided). It gives `head_parser`'s result and refusals on its cases, the parser fuzz
      corpus and fuzzed input, whole, in every split and a byte per buffer
      (`http_request_parser_test`, `http_request_parser_fuzz`). Historical wall
      results are in `plan/reviews/2026-12-11-gaps/10-prototype.md`, step 2;
      current off-main experiments and remaining acceptance gaps follow.
  - [ ] Split at every offset, the kernel takes more instructions than `head_parser`
        split the same way: 6,039.7 against 5,828.8 a head (+3.6%, `insn.py`, the mean
        over the 457 offsets of `http_bench`'s 456-byte head), though 4.0% less time
        (672.5 against 700.6 ns); whole it is 5,620.3 against 5,713.3 (-1.6%), 574.8
        against 634.2 ns.
  - [x] Reject current off-main split source adoption (decision 0119 item 6):
        `codex/m5-parser` c914740a measured all 459 cuts of a 458-byte fixture.
        Baseline/candidate instruction maxima were 6171.451 at 205/6171.435 at 440;
        candidate mean 6031.596 versus matched-parser 5912.687, with localized
        regressions about six instructions. Wall maxima are separate variable
        observations. The older mean above is not a matched current baseline.
  - [x] Reject adoption of the off-main HTTP/2 frame-header and QUIC integer
        kernels, implemented/tested/fuzzed/measured on that branch. Protocol-kernel
        instruction means improve with pointer lookahead but remain well above
        matched existing decoders; completed evidence does not imply adoption.
  - [x] Independent functional review of `parse` and `request_parser` at the final
        off-main checkpoint: [report](reviews/2026-12-20-m5-prototype.md) and its
        full-read inventory. No parser finding; measured acceptance gaps remain open.
- [ ] `uring::tcp_stream` on the contract with a buffer ring, then the `http` server on
      it: through the adapter first, then natively, with each refill policy. Measure the
      cost per request, the system calls, and the memory per idle connection.
  - [x] `uring::tcp_exchange_stream` on the contract over a provided-buffer ring
        (`uring::buffer_ring`, the refill being the lease's release), passing
        `stream_exchange_contract` over loopback (`uring_exchange_test`); the `http`
        server unchanged on it through `io::stream_as_byte_stream`, passing the interop
        tests (`http_interop_exchange`, `http_pipeline_interop_exchange`). Numbers in the
        write-up (`10-prototype.md`, step 3).
  - [ ] Through the adapter a request costs more than on `tcp_stream`: 6,700.2 against
        6,246.2 instructions (+7.3%, `insn.py`, client included), 13,462 to 13,778
        against 12,937 to 13,038 ns; system calls are equal (2 `io_uring_enter`, 4 SQEs a
        request) and an idle connection still holds its 16 KiB buffer, plus 208 bytes.
  - [x] Evaluate off-main native HTTP with carry/append/adjacent policies: canonical
        m5-http-comparison-results.md and m5-tap-closing-validation.md preserve completed
        experiment evidence. Decision 0119 rejects adoption for joint cost/call failures;
        current-main HTTP retains its byte-stream server and head_parser. Source-bound
        caller work and reader arena growth remain open requirements below and above.
  - [x] `buffer_ring` takes its buffers from the pool on demand: it registers `entries`
        slots (16 bytes each, the most buffers it holds) and keeps `spare` buffers in the
        kernel's ring, taking one more when a receive leaves fewer or finds it empty, and
        giving a released buffer back to the pool once the ring holds twice `spare`; a
        receive waits only when the pool gives none or every slot holds a buffer
        (`uring_exchange_test`, 4 cases). Numbers in the write-up (`10-prototype.md`,
        "The buffer ring's growth").
    - [ ] Through the adapter a request costs 23 instructions more with the growth:
          6,723.2 against 6,700.2 (+0.3%, `insn.py`; wall time within noise), the
          top-up check in `take()` and the counts.
    - [ ] Past the kernel's 32,768 slots a ring cannot grow; a second buffer group
          (receives switched to it) would lift that, and is not built.
  - [ ] Incremental buffer rings (`IOU_PBUF_RING_INC`, the adjacent refill: the installed
        kernel header lacks the flag) and multishot receive are not used.
    - [x] Reject completed off-main adjacent source adoption (decision 0119 item 6).
          Source1e559745 and matched benchmark653752e8 remain on
          `codex/m5-adjacent`; the
          [self-review](self-reviews/2026-12-20-11b-adjacent-receive.md) records
          passing selected ownership/reader/HTTP proofs, full gates and unchanged
          unselected allocated sizes. Tiny instructions rose 3.59% versus adapter;
          ring calls did not fall. Per-fd groups add a mapped page and initial/warm
          root retention. These results do not waive the acceptance criteria.
    - [x] Reject adoption with the experiment's remaining boundaries (decision 0119):
          shared-group ordering/progress and universal kernel/source support are
          unproved, as are exhaustive state-heap/mmap/unregister fault injection,
          adjacent record-endpoint coverage, actual HTTP coroutine-frame allocation
          and universal copy totals. Existing carry/append record tests and reader
          counter subsets do not establish those claims. Decision 0119 rejects this
          mechanism without claiming those missing proofs.
  - [x] Reject adoption of the completed off-main `seam_iterator` pointer experiment:
        HTTP mean instructions rise slightly, several cuts regress and selected
        code grows. The HTTP objective remains unsatisfied. Evidence and process:
        [parser self-review](self-reviews/2026-12-20-11b-parser-experiments.md),
        with the full report retained on `codex/m5-parser` c914740a.
  - [x] Independent functional review of `tcp_exchange_stream`, buffer rings and
        adjacent/native integration at the final off-main checkpoint:
        [report](reviews/2026-12-20-m5-prototype.md). This is review completion,
        not source adoption or a passing acceptance verdict.
    - [x] Correct current-main PRV-02 ordinary SEND length/progress boundaries:
          signed-length chunks, zero completion failing the current write and queued
          followers, and adapter lease-width chunks retaining full logical progress
          and final shutdown options. Bounded actual-path regressions, GCC/Clang/ASan,
          shared suites and both complete component gates pass. See
          [repair results](adhoc/m5-exchange-bounds-results.md) for proof provenance,
          selected costs and the distinction from large-payload execution.
      - [x] Conditional off-main SEND/chunk/progress carry-over is inapplicable:
        decision 0119 imports no frozen adapters; current-main corrections stay.
- [x] Evaluate the off-main TLS record endpoint using phase 10's code: preserved
      m5-tls-record-results.md supplies functional evidence; decision 0119 rejects
      endpoint import. The existing TLS byte-stream adapter is retained.
- [ ] Parts counting in `buffer_pool` and `lease::split_front`, benchmarked against
      `basic_slice` and `std::shared_ptr`.
  - [x] Reject tested constructor/raw API migration at the verdict (decision 0119).
    The completed `codex/m5-parts` experiment remains off main:
    ordinary pools need opt-in, and ring/arena-growth sources lack retaining
    operations. See the
    [counted-parts self-review](self-reviews/2026-12-20-m5-counted-parts.md).
  - [x] Reject the tested representation for failed strict unselected-cost criteria
    (decision 0119): versus runtime 71d4405d, KVM adds 16 data/24 unwind/24 relocation bytes;
    AArch64 adds 2048 text/16 data/24 relocation bytes; ordinary object ownership adds
    4 instructions. The unchanged ordinary local pair rises 93.1→150.1 instructions
    versus pre-query prototype fd1fab7d. These are off-main experiment observations,
    not regressions claimed against current main or criteria waived by smaller text.
  - [x] PRV-03 ownership-table documentation is inapplicable without table adoption
        (decision 0119 item 7). Current-main HTTP detach prose independently corrected:
        head storage is in the request arena; body retention does not retain the head.
- [x] The holes file 08 lists are answered as supported/unsupported boundaries in the
      preserved m5-holes-results.md (decision 0119 item 6), not implemented features:
  - multicore: per-core rings, moving a connection between cores, a send ring with
    several writers;
  - encoders that write headers and frames straight into the send ring;
  - memory under pressure: an empty pool, a slow reader pinning buffers, a budget;
  - serving a file to a socket;
  - accept, connect, listeners, datagrams and timers under the new shape;
  - the constrained profile's per-stream state and code size;
  - the breaking-change policy for the preview libraries.

  It also settles file 08's questions 3 (HTTP field values whole or in pieces; whole is
  the default) and 4 (vector over-reads into slop) by measurement.
- [x] The verdict is recorded in decision 0119, superseding 0053/0054: joint request
      cost/syscall criteria fail; idle improvements do not waive them. Tokenless
      replacement, adjacent/parser/slop adoption and tested counted tables rejected.
      Existing APIs and WRITE requirements stay; source/parts implementation stays open.
- [x] A uring descriptor's operations are listed per descriptor, not found by a table
      scan (from the
      [M5 host HTTPS self-review](self-reviews/2026-12-21-12g-host-https-handshake.md)):
      `prep` links each operation into its descriptor's intrusive list (a table indexed
      by descriptor number, doubled from 64 from the page source), the terminal
      completion unlinks it after its handler, and `close_fd` cancels only that list's
      operations by their own keys and closes at the last one's terminal completion: O(1)
      per close beyond the descriptor's own operations. `close_after_terminal`,
      `in_kernel` and the payload's `close_after` are gone. Tests: `uring_descriptor_test`
      (6 cases, several receives on one socket each ended by close), the descriptor
      entries of `hal/linux/uring/tests/mutations.json`.
  - [ ] The cancel walk stays one cancel per listed operation by key;
        `IORING_ASYNC_CANCEL_FD | ALL` was not adopted (the list makes the walk bounded
        by the descriptor's own operations already).
- [x] `uring_test`'s `io_uring_enter failed: errno 9` (EBADF) is no teardown defect: it is
      the expected death message of "a persistent submission error panics instead of
      spinning", whose forked child hooks enter to return -EBADF. It printed on every run
      of the whole binary, and check.py shows a run's output only when a case fails, so
      it appeared beside an unrelated failing assertion (reproduced by making line 747's
      check fail). The child's stderr now goes to a pipe the parent reads, and the case
      checks the message.
- [ ] A ring destroyed while an `fd_handle` or exchange stream still refers to it is a
      contract violation that only ASan finds, and only when the ring's frame fits
      ASan's fake stack (the Linux host's HTTPS listener outlived `run_with`'s ring
      until 7f0721efb; the old 1024-slot inline table hid it). `~ring` panics while any
      remain (a count of live handles and streams), so the defect fails on every
      compiler; that changes uring's contract, so decide it with its cost.

## Resources grow; exhaustion fails at once (decision 0124)

The owner, 2026-12-21: no part of the library waits for a free buffer; resources grow
until the system is out of memory, and exhaustion is answered at once. Approved as a plan:
these four items are M5; the HTTP/2 and native-stack tables open M6 (phase 12h,
"Resources grow at run time"). Order: L1 first, then L2 with L3, then L4.

- [x] L1. Buffer waiting removed (decisions 0120, 0122, 0123 and 0121's waits, superseded
      by 0124): `web::buffer_waits` and its host headers (`buffer_waits_option.hpp`,
      `waiting_buffers.hpp`, `waiting_config.hpp`, `host_buffer_waits.hpp`, the
      `hello_web_waits_*` and `m1_sim_waits` tests); http's `sources.hpp` path
      (`detail/server_sources.hpp`, `source_stream.hpp`; the plain path's "no connection
      buffer: 503" stays); http2's source waits and DATA parked on a dry pool (refuse at
      once: RST_STREAM, or 503 before HEADERS are answered; parking on a stream's own
      `body_buffers` window stays); `io::waitable_buffer_source`, `buffer_release_signal`
      and the `notifying_*buffer_pool` family; uring's `buffer_waiter`, `wait_for_buffer`,
      `wait_for_release`, `recover_source`, `recover_capacity` and
      `retry_selected_capacity`; the buffer-wait examples (`hello_exchange.cpp`,
      `source_exchange_listener.hpp`); the mDNS responder's sleep-and-retry on an empty
      receive pool; `after_failed_accept`'s back-off on `no_buffer_space` (kept for
      EMFILE/ENFILE). Reword the contract (`io/concepts.hpp`, `io/error.hpp`, `arena.hpp`,
      decision 0096 item 4.4's citations) to "exhaustion is answered at once". Done when
      no wait on exhaustion remains (grep the removed names and `pause_until` callers on
      `no_buffer_space`), the twin and the server unit tests prove 503 at once (the Linux
      and UEFI hosts share that code; their pools cannot run dry short of real OOM), and
      the footprint of hello_web and hello_minimal is no larger on any host. Landed: the
      names above are gone (`hello_exchange.cpp` stays, restored to the plain server); a
      dry pool is answered at once in uring (`no_buffer_space`, `exchange_stats::no_buffer`,
      `buffer_ring_stats::refusals`), http2 (close, REFUSED_STREAM or 503), the mDNS
      responder (one receive lease held for its run; none at start ends `run()`,
      counted) and the twin (`twin_limits`: 503 at once, counted in `no_buffer`). The
      Linux host raises RLIMIT_NOFILE to its hard limit and refuses (exit 2) a
      connection limit the descriptors cannot cover. Against the merge base fc653aa4
      (`footprint.py diff --symbols`), L1 alone: hello_web `.text` -2176 (kvm-x86_64),
      -2048 (qemu-aarch64), -3328 (linux-gcc); hello_minimal +0, +0, +320.
  - [ ] hello_minimal on linux-gcc grows by `reserve_descriptors` (241 bytes; `.text`
        +320 with its call), the descriptor check the lead directed; no other host
        grows.
  - [x] The accept back-off is `io::accept_gate`'s now (L2's shared failure path): kept,
        counted, for `no_buffer_space` (kernel ENOBUFS/ENOMEM; a table that cannot get
        memory) and for `no_descriptors` with no connection open, which have no event to
        wait on (decision 0124 item 3); op-slot exhaustion no longer reaches accept short
        of memory, since the table grows.
  - [ ] The mDNS responder pauses before re-taking its receive lease after a thrown
        receive failure (the lease went back in the unwinding); with none, `run()` ends,
        counted. `examples/https/https_app.hpp`'s `accept_errors` count has no test.
- [x] L2. uring and the simulation backend grow their operation tables:
      `io::growing_op_table` (`growing_op_table.hpp`: 16 KiB chunks from an
      `op_page_source`, stable slot addresses, generation-guarded ids with a floor above
      a given-back chunk's, a wholly free chunk given back keeping one spare) beside the
      fixed `op_table<Payload, N>`, which stays for device queues (its span mode goes);
      both share `detail::op_table_base`. `sized_ring<MaxOps>` goes; `ring::init(entries,
      operations)` sizes the CQ (twice the larger, at most `max_completions`; NODROP past
      it) and the Linux host passes twice its connection limit. The provided-buffer
      ring's `entries` bound only the buffers waiting in the kernel; readers hold up to
      `max_ids` (the kernel's 16-bit ids) besides, and a receive ends `no_buffer_space`
      only when the pool gives none. The per-descriptor lists above landed with it.
      Done-when: `hello_web_many_linux` (1200 connections held at once on the Linux
      host, each served, the 1201st answered 503; under a second); `multicore-http`
      drops its `static_assert` and passes its operations to `init`; uring_test's "an
      operation that cannot get a slot's memory fails at once" (a page source that
      refuses). Mutations in `libraries/io/async-io/tests/mutations.json` (one capping
      the table at 1024 slots, which `hello_web_many_linux` kills) and
      `hal/linux/uring/tests/mutations.json`.
  - [ ] Multishot accept (`IORING_ACCEPT_MULTISHOT`) is not built: each accept is still
        one request. The accept loop's timed pause on op-slot exhaustion is gone anyway
        (the table grows; only memory refuses a slot).
  - [ ] A buffer group holds at most `buffer_ring::max_ids` (65535) buffers out at once;
        past it a receive ends `no_buffer_space`. A second group would lift it; no test
        reaches it (its guard keeps an `expect: survives` entry).
  - [ ] The CQ size from `init`'s `operations` has no test that tells it from a smaller
        one: past it the kernel keeps completions (NODROP), so only speed differs.
  - [ ] One shared accept loop instead of six hand-written ones (http's `serve_with`,
        http2's server, web-host `bulk.hpp`, `detail/https_server.hpp` twice, the UEFI
        host, `examples/https/https_app.hpp`). Landed: their failure path is one,
        `io::accept_gate` (`accept_gate.hpp`), each loop's failure branch one awaited
        call. EMFILE and ENFILE have a code of their own (`errc::no_descriptors`, a
        value of accept); with connections open the loop waits for one to end (each
        server's connection end calls `connection_ended()`, which wakes every loop of
        the server; no timer), and with none it keeps the counted pause, as kernel
        ENOMEM/ENOBUFS do (decision 0124 item 3). `bulk.hpp`'s and `https_app.hpp`'s
        spawns go through `http::spawn_started`, a refused frame closing and counting the
        connection (`bulk_stats::frame_refusals`, `refused`). Tests:
        `async_io_accept_gate_test.cpp` (7 cases in `async_io_test`),
        `http_accept_integration_test` (EMFILE on real io_uring sockets: the loop waits,
        the backlog's connection is served once one ends, one error counted).
    - [ ] Admission stays in each loop (the 503 write, the HTTPS budget, the slots): the
          six differ there, so they are six loops sharing one failure path, not one
          loop. One loop needs an admission policy concept first, with its footprint
          measured; do it with multishot accept, its only caller, as a batch of its own.
          Multishot keeps one operation slot alive across several completions, which
          the op table and the per-descriptor lists (one final completion per slot) do
          not yet allow, and the listener needs a queue, bounded by the connection
          limit, for connections accepted before anyone asks for them.
    - [ ] The hosts' start-up service spawns are not converted to `spawn_started`.
    - [ ] The gate grows the images instead of winning back L3's growth (`footprint.py
          diff --symbols --base 7109ad4d5`, the whole batch): hello_minimal `.text`
          +1024 (kvm-x86_64), +0 (qemu-aarch64; symbols +880), +2816 (linux-gcc, most
          of it the growing table); hello_web +1696, +2048, +2496. `accept_wait`'s
          constructor, `after` and `wake` are 534 bytes on kvm-x86_64; each loop grows
          100 to 450 bytes with the larger awaiter in its frame. An out-of-line wait (one
          non-template body per executor type) is the likely saving: an inline
          retry-at-once fast path and an out-of-line sleeping path. Before M5's last
          line: the growth is in every image.
    - [ ] A connection whose descriptor close is deferred (operations still in the
          kernel) wakes the loop before its descriptor is free; the loop then waits for
          the next end, which an idle connection's timeout bounds.
- [x] L3. A coroutine frame that cannot be allocated fails its spawn, not the process:
      `frame_allocate` throws `out_of_space` (`no_space`) from the coroutine's call; the
      detached starter's frame is taken without a throw, and `executor::spawn`,
      `task_scope::spawn` and `start_detached` return false on its refusal. The
      connection tasks of `http::serve`, `http2::serve` and web_host's `https_server`
      take the accepted stream by reference and move it in before their first
      suspension (spawn is eager: `executor_test`'s "spawn and task_scope::spawn run the
      task to its first suspension before they return" pins it), so a refused frame
      leaves the stream with the accept loop: HTTP/1.1 answers the busy 503 (plain
      web_host too), HTTP/2 and TLS close, all counted in `frame_refusals`; a connection
      a later refusal ends is closed and counted. Tests with `counting_frames`' refusals:
      `http_failure_test` (503, the next served; a request frame; a lingering
      rejection's), `http2_adapter_test`, `host_https_reason_test` (plain and TLS),
      `coro_exception_test`.
  - [ ] An HTTP/2 awaited handler's refused frame is a 503 (`no_frame`, which predates
        L3), untested: `stream_run` takes its frame from the default pool only. (A
        refused connection frame closes by design: no connection state exists to send
        SETTINGS or a stream's 503 from.)
  - [ ] Spawns not converted, where a refused frame still throws through the spawning
        coroutine into the detached starter's panic: web_host `bulk.hpp`'s sessions
        (test services), `examples/https/https_app.hpp`'s `serve_one`, the hosts'
        service spawns at start (mDNS, NTP, DHCP, the log drain: once, not per request).
  - [ ] Untested: a starter's refusal (`executor::spawn`'s and `task_scope::spawn`'s
        false, `make_detached`'s null; the default pool cannot be made to refuse in a
        test), `run_tls`'s catch of a refusal after the handshake, and a refusal of
        `quiesce`'s frame after it (which still escapes). `frame_refusals` is not in
        `/stats`.
  - [ ] L3 costs hello_minimal the accept loop's catches (L1 and L3 together against
        fc653aa4, `footprint.py diff --symbols`): `.text` +160 on kvm-x86_64, +0 on
        qemu-aarch64, +960 on linux-gcc (of which L1's +320); hello_web stays smaller
        (`.text` -3520, +0, -2112).
- [x] L4. HTTP bodies and responses beyond one buffer: a buffered or awaited request body
      that does not fit behind its head is gathered into the request's arena up to
      `max_body` (a declared length in one run, a chunked body spilled by doubling;
      `detail/server_head.hpp`, HTTP/2's `gather`); a buffered response chains further
      buffers from the response pool (`http::response_more`, out of line and cold in
      `src/response_more.cpp`), and a head longer than `header_room` is formatted into
      the response's overflow and sent as its own first piece; response fields past the
      8 inline and trailers past the 4 inline (fast-path sizes, not limits) go to the
      response's arena, HTTP/2's field table too; HTTP/1 field counts are 32-bit. Memory
      refused is 503 at once (`arena_refusals`, `response_refusals`). Tests:
      `http_bodies_test` (9 cases: 60 KiB length and chunked bodies, a 100 KiB response
      and its HEAD, 20 fields, the refusals), `http2_bodies_test` (7 cases),
      `web_json_serve_test` (a 100 KiB JSON result over HTTP/1.1 and HTTP/2),
      `web_json_test`'s 100 KiB cases. Footprint against 9a183b934 (`footprint.py diff
      --symbols`, .text bytes), in the sub-item below.
  - [ ] The cost of L4 in programs whose responses fit, against 9a183b934 (`.text`
        bytes): hello_minimal +5904 on kvm-x86_64, +6288 on qemu-aarch64, +5067 on
        linux-gcc; hello_web +14320, +12288, +7104. About 3.1 KB is the cold out-of-line
        growth every server links (on kvm-x86_64: `response_more::append` 656,
        `spill_chunks` 422, `response_more::add` 345, `start_gather` 259, `make` 218,
        `spill_room` 197, `write_long_head` 158, `next_piece` 154), accepted as the
        design (decision 0124). The rest is inline in the coroutines (hello_minimal
        kvm-x86_64: `respond` +959, `buffered_request` +668, `read_body` +264,
        `send_error` +252) and, in hello_web, the error page (+2065, its cut) and
        `write_time_status` (+1506). One pass moved the reply's teardown out of line and
        pinned `json::basic_writer::value` out of line (hello_web +38560 before it). A
        footprint gate on one hello_web metrics lambda's size would keep that inlining
        from coming back unseen.
  - [ ] `detach` refuses a request whose body was gathered into the arena (counted in the
        budget's `refused`, documented in http's README; `take_arena` keeps such a body).
        What would let it carry one: `detach` moving the request's arena into the retained
        request, the connection adopting a fresh arena; the cost is an arena (its first
        block) per retained request.
  - [ ] A streamed HTTP/1 response's head longer than `header_room` is still 500
        (`oversized_heads`); only buffered responses format a long head into the
        overflow.
  - [ ] The HTTP/1 trailer section of a streamed response is written into one response
        buffer.

## The contract, before HTTP/3

Adopted ahead of phase 11's HTTP/3, so HTTP/3 is written once on the contract that
stands (the owner, 2026-12-17).

- From phase 12h, The I/O path (the owner, 2026-12-17):
  - [ ] The contract as accepted, across the simulator, `uring` and the native stack
        (GAP-28, GAP-30; decision 0119). Existing current APIs are retained; adoption
        requirements below remain M5 work before HTTP/3.
    - [x] Reject the tokenless bridge: preserved full legacy comparison fails local
      pending-read cancellation; compatible subsets never establish full compatibility.
    - [x] Implement optional source-bound READ over selected fixed/paged sources and
      the B-to-stream adapter (decision 0120): queued release/recovery acquisition,
      no timed retry/spin/exhaustion refusal, local cancellation and terminal ownership.
      Shared actual Linux/native/sim fixed+paged lifecycle proofs pass GCC/Clang/ASan;
      strict unselected fixed/paged witnesses have zero measured allocated/symbol delta.
      Full pools/async-io gates pass. [Evidence and selected costs](adhoc/m5-source-wait-cost.md).
    - [x] Bind sources at composition roots and migrate actual source-bound callers:
      superseded by decision 0124 (the owner, 2026-12-21); the waiting sources are
      removed by L1 ("Resources grow; exhaustion fails at once"), not bound further.
      What was built is recorded below.
      - [x] Preserve selected exchange-native source capability through Linux provided
        rings and simulated exchange ends (decision 0121). Actual fixed/paged endpoints
        share release/recovery, cancellation, close, multiple-waiter and successful
        data-drop/reuse proof on GCC/Clang/ASan. Strict default allocated/symbol cost
        remains zero; all three changed component gates pass. This selects typed
        fixture callers, not production HTTP/application roots. [Evidence and costs](adhoc/m5-exchange-source-cost.md).
      - [x] Bind native operation-slot/SQE availability to selected blocking-source
        observation without idle source polling (decision 0121). Actual TCP/NOP
        slot/SQE pressure, both buffer/capacity orderings, active progress, cancel/close,
        two waiters through exec::run(binding), idle entry, unrelated CQEs and custom
        native waiters pass GCC/Clang/ASan. Eight focused mutation proofs and the
        complete uring gate pass. No additional inactive allocated cost: headline
        sections/symbol bytes unchanged; Clang HTTP unwind shrinks four bytes with
        two zero-size label renames. [Proof and costs](adhoc/m5-native-capacity-cost.md).
      - [x] The HTTP server waits for its request and response buffers when its stream
        carries their sources (decision 0122): `serve_sources`, with `http_hello_exchange`
        as its Linux root. Recovery, deadlines, stop, detached bodies and reuse pass over
        simulated streams, the native stack and io_uring, with fixed and refusing paged
        pools; pulling and mixed handlers, a held pipelined response's own time, the 503
        over the connection limit and bytes accepted at the deadline over simulated and
        scripted streams. The ordinary server's symbols and frames are unchanged.
        [Costs and tests](adhoc/m5-http-source-cost.md).
      - [x] A response held for the next pipelined request goes out on every end of that
        request on the ordinary server: before the close when a mixed handler's streamed
        response calls `abort()`, or finds no response buffer, before its head; and in
        front of the 503 for a head the arena's memory refuses with the response pool
        empty, the 503 in the connection buffer. Each was a 0-byte reply. Three cases in
        `http_mixed_test` and `http_entries_test`, five killed mutants (one defensive
        line kept as `survives`); the server's Clang and GCC frames are unchanged.
        - [x] The waiting (sources) server's own case: superseded, the waiting server
          is removed by L1 (decision 0124).
        - [x] A streaming handler that sets a status outside 200 to 599 and returns
          without `finish()` gets its 500 (counted in `invalid_status`) behind any held
          response, then the close: `stream_request` checks the status of a response
          whose head has not gone out and that was not aborted, before the body is
          drained. Its error goes in the connection buffer when the response pool is
          empty; `abort()` still sends nothing, and a status changed after the head went
          out changes nothing. Four cases and one path more in `http_mixed_test` (the
          streamed side of a mixed handler, which shares `stream_request` with the
          streaming kind; `http_test.cpp`'s streaming handler is at its size limit), four
          killed mutants in `tests/mutations.json`.
          - [ ] Such a status now outranks a failed request body's own status (400, 408,
            413, 431, 503): the client gets 500 and `bad_requests` is not counted, as
            already when the handler had flushed. Tested; the owner may prefer the body's.
          - [ ] Its code, against 039a31ae (`footprint.py diff --symbols`): `hello_web`
            +102 symbol bytes on kvm-x86_64 (.text +96), all in `stream_request`.
            qemu-aarch64 and linux-gcc not measured.
        - [ ] The fix's code, against 1061b42c (`footprint.py diff --symbols`):
          `hello_web` +136 symbol bytes on kvm-x86_64 (.text +96; the `.efi` +512 bytes),
          +160 on qemu-aarch64 (.text +0), +186 on linux-gcc (.text +128), in
          `stream_request`, `send_error` and `one_request`; `hello_minimal` -67 on
          kvm-x86_64 (.text -80) and +48 on qemu-aarch64 (.text +0).
      - [x] An application asks its web host to wait for HTTP buffers: `web::buffer_waits`,
        off by default, on the Linux, UEFI and simulated hosts, for HTTP/1.1 over TCP and
        TLS (decision 0123). `web_app_linux` and `web_app_linux_tls` select it. Recovery
        for both pools, a request's wait run out and the stalled upload's 408 pass in the
        twin, on Linux and in a UEFI image under QEMU. An image without the option is
        unchanged. [Costs and tests](adhoc/m5-app-source-cost.md).
        - [x] The other compositions selecting waiting, and a release hook on the page
          heap to wake waiters: superseded, no composition waits (L1, decision 0124);
          answering with a 503 at once is the rule.
        - [x] The waits tests' 45 to 59 s, the waits' twin-only deadline test,
          `wait_response`'s three awaits and the waiting server's throughput: superseded,
          `web::buffer_waits`, its tests and the waiting server are removed by L1
          (decision 0124).
        - [x] `hello_minimal` on qemu-aarch64: `option_services::config_of` back to its
          size before 0123 after L1 (`footprint.py diff --symbols --base 49d4d854a^`:
          `.text` +0, `config_of` and `option_services` absent from the 43 names that
          differ, which other merges since changed; so `--same` exits 1 on those, not
          on this path). Against L1's merge base the `option_services` constructor is +4.
      - [x] A frame budget for the waiting connection: `http_frames_sources` over
        `http_sources_test` (tests/frames_sources.json, removed with it by L1), beside `http_frames` and
        `http_frames_awaited`, on linux-gcc and linux-clang. The test's own handlers and
        sources are left out of its numbers, so a program that selects sources still
        checks its whole connection frame.
      - [x] A native TCP read whose bytes went straight into the lease also takes those that
        reached the receive ring before it resumed, up to the lease's room
        (`read_awaiter::await_resume`, which IPv6 streams share). A read detached by a close or
        an abort still returns its lease's bytes alone.
        - [ ] What that saves is not measured: the reads and window updates per response,
          and bulk receive, before and after.
    - [ ] Design and implement independent mutable receive parts across required sources,
      preserving strict zero inactive cost for plain leases. Reject only the tested
      representation; immutable local_slice and borrowed WRITE spans do not satisfy it.
      No new ownership/control representation is selected or proved by this verdict.

## IPv6 on the hosted sockets

- [x] IPv6 on the hosted sockets: `uring`'s TCP and UDP over `sockaddr_in6`. The Linux
      composition lags the no-OS one there, and the three-implementations rule is unmet
      for IPv6 streams and datagrams (GAP-29). `vtr/uring/net6.hpp`: `tcp6_stream`,
      `tcp6_listener`, `connect` and `udp6_socket`, dual-stack as the native stack's
      (`IPV6_V6ONLY` off whatever `net.ipv6.bindv6only` says, IPv4 peers mapped, the
      destination from `IPV6_PKTINFO`); `uring_ipv6_test` runs the stream and datagram
      contracts over ::1 and over IPv4 through them (the native stack and the simulator
      pass the same suites), mutations in `uring`'s `tests/mutations.json`.
  - [ ] Multicast group joins and the hop limit on `udp6_socket` (the IPv4 socket's
        `multicast_group` and `set_ttl`): no Linux composition needs them until a Linux
        mDNS or DHCPv6 part.
  - [ ] IPv6 socket and stream sources for a resolver (`udp6_socket_source`,
        `tcp6_stream_source`), and a scope id for link-local peers.

Verdict: decision 0119 supersedes 0053/0054. The implementation requirements above
remain open; this is not phase or M5 completion.

Exit criteria: the verdict is recorded, the contract as accepted is implemented across
the simulator, `uring` and the native stack before HTTP/3, and IPv6 on the hosted
sockets is implemented. Buffer rings on by default and multishot receive are 12h's
(M6); the other backends are
[phase 11c](phase-11c-io-backends.md) (epoll) and 13g (the Windows backends).
