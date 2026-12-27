# Phase 11b: One I/O model, its prototype and verdict (M5)

Since 2026-12-17, when the phases were aligned with the milestones, this phase holds what
hello-web (M5) takes from it: the prototype, its verdict and the contract's adoption
across the simulator, `uring` and the native stack before phase 11's HTTP/3, and IPv6
on the hosted sockets. Buffer rings on by default, multishot receive and "Later"
moved to 12h (M6). This follows the owner's 2026-12-17 ordering recorded in
[the milestone definitions](../milestones.md) and "The contract, before HTTP/3" below.

From the gap review (`plan/reviews/2026-12-11-gaps/`, files 03 to 08). Placed by Claude
under the delegation, 2026-12-11. Split on 2026-12-13 (the owner): the epoll backend is
[phase 11c](../phase-11c-io-backends.md), the Windows backends 13g (since 2026-12-17).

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
The resolution is recorded in [decisions and risks](../decisions-and-risks.md).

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
  - [x] `io::send_ring` has one producer; several writers (a hole listed below) are not
        handled. Closed without the change (the lead, 2026-12-24): answered as an
        unsupported boundary in decision 0119 item 6 ("multiple-producer send ring")
        and the holes item below, as single core first asks. The alternative was
        a multi-producer ring, which is multicore work.
  - [x] Completed unawaited terminal operations may be dropped (decision 0119 item 5):
        successful read data is discarded and its lease released. Pending operations
        and completed-but-unresumed coroutine guards remain.
    - [x] Prove successful data-drop/release/reader reuse with queued successful data:
      queue-stream regression plus the shared selected adapter suite over actual
      Linux/native/sim byte streams, each with fixed and paged sources. Pending and
      completed-but-unresumed guards remain. See [source wait proof](../adhoc/m5-source-wait-cost.md).
  - [x] Correct the current-main adapter paths corresponding to PRV-01 and PRV-04 from the
        [fresh prototype review](../reviews/2026-12-20-m5-prototype.md): retain the
        shutdown adapter's native operation through terminal completion; define
        shutdown failure observation; cover an issued pending read dropped before
        awaiting. Stable state retains native handles/awaiters through close, abort,
        moves and destruction; shutdown failures have consume-once observation with
        native-terminal precedence and retained input. The pending-read regression
        failed on main before its guard repair. GCC/Clang/ASan pass 88 ordinary cases
        and 2 isolated allocation cases; simulation's 20 cases and HTTP interop pass.
        The complete async-io gate passes. Evidence and selected correction costs:
        [repair results](../adhoc/m5-adapter-repair-results.md). Completed-read policy is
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
        off-main checkpoint: [report](../reviews/2026-12-20-m5-prototype.md) and its
        full-read inventory. No parser finding; measured acceptance gaps remain open.
- [x] `uring::tcp_stream` on the contract with a buffer ring, then the `http` server on
      it: through the adapter first, then natively, with each refill policy. Measure the
      cost per request, the system calls, and the memory per idle connection.
  - [x] `uring::tcp_exchange_stream` on the contract over a provided-buffer ring
        (`uring::buffer_ring`, the refill being the lease's release), passing
        `stream_exchange_contract` over loopback (`uring_exchange_test`); the `http`
        server unchanged on it through `io::stream_as_byte_stream`, passing the interop
        tests (`http_interop_exchange`, `http_pipeline_interop_exchange`). Numbers in the
        write-up (`10-prototype.md`, step 3).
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
  - [x] Reject adoption of the completed off-main `seam_iterator` pointer experiment:
        HTTP mean instructions rise slightly, several cuts regress and selected
        code grows. The HTTP objective remains unsatisfied. Evidence and process:
        [parser self-review](../self-reviews/2026-12-20-11b-parser-experiments.md),
        with the full report retained on `codex/m5-parser` c914740a.
  - [x] Independent functional review of `tcp_exchange_stream`, buffer rings and
        adjacent/native integration at the final off-main checkpoint:
        [report](../reviews/2026-12-20-m5-prototype.md). This is review completion,
        not source adoption or a passing acceptance verdict.
    - [x] Correct current-main PRV-02 ordinary SEND length/progress boundaries:
          signed-length chunks, zero completion failing the current write and queued
          followers, and adapter lease-width chunks retaining full logical progress
          and final shutdown options. Bounded actual-path regressions, GCC/Clang/ASan,
          shared suites and both complete component gates pass. See
          [repair results](../adhoc/m5-exchange-bounds-results.md) for proof provenance,
          selected costs and the distinction from large-payload execution.
      - [x] Conditional off-main SEND/chunk/progress carry-over is inapplicable:
        decision 0119 imports no frozen adapters; current-main corrections stay.
- [x] Evaluate the off-main TLS record endpoint using phase 10's code: preserved
      m5-tls-record-results.md supplies functional evidence; decision 0119 rejects
      endpoint import. The existing TLS byte-stream adapter is retained.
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
      [M5 host HTTPS self-review](../self-reviews/2026-12-21-12g-host-https-handshake.md)):
      `prep` links each operation into its descriptor's intrusive list (a table indexed
      by descriptor number, doubled from 64 from the page source), the terminal
      completion unlinks it after its handler, and `close_fd` cancels only that list's
      operations by their own keys and closes at the last one's terminal completion: O(1)
      per close beyond the descriptor's own operations. `close_after_terminal`,
      `in_kernel` and the payload's `close_after` are gone. Tests: `uring_descriptor_test`
      (6 cases, several receives on one socket each ended by close), the descriptor
      entries of `hal/linux/uring/tests/mutations.json`.
- [x] `uring_test`'s `io_uring_enter failed: errno 9` (EBADF) is no teardown defect: it is
      the expected death message of "a persistent submission error panics instead of
      spinning", whose forked child hooks enter to return -EBADF. It printed on every run
      of the whole binary, and check.py shows a run's output only when a case fails, so
      it appeared beside an unrelated failing assertion (reproduced by making line 747's
      check fail). The child's stderr now goes to a pipe the parent reads, and the case
      checks the message.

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
  - [x] The accept back-off is `io::accept_gate`'s now (L2's shared failure path): kept,
        counted, for `no_buffer_space` (kernel ENOBUFS/ENOMEM; a table that cannot get
        memory) and for `no_descriptors` with no connection open, which have no event to
        wait on (decision 0124 item 3); op-slot exhaustion no longer reaches accept short
        of memory, since the table grows.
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
  - [x] Multishot accept (`IORING_ACCEPT_MULTISHOT`): `uring::multishot_listener`
        (`multishot.hpp`, `src/multishot.cpp`) keeps one request, its slot pending across
        completions (`op_table_base::more`, a stale id counted), rearmed when the kernel
        ends it (no F_MORE: EMFILE, a cancel); connections no accept waits for are queued,
        bounded by the limit given (the Linux host's connection limit), and past it, or
        with the queue's memory refused, closed and counted at once (`multishot_stats`).
        The Linux host's HTTP and HTTPS listeners use it (`listen_on`); the native stack,
        the simulator and UEFI link none of it (their footprints unchanged). Tests:
        `uring_multishot_test` (11 cases), two in `async_io_test`; the listener contract
        (`vtr/io/testing/listener_contract.hpp`) over uring's plain and multishot
        listeners and the native stack's. Mutations in `hal/linux/uring/tests/mutations.json`
        and `libraries/io/async-io/tests/mutations.json`.
    - [x] The host's descriptor reservation counts each served listener's queue: the Linux
          web host's `descriptors_needed` (`linux/include/vtr/web/app.hpp`) is the
          connections, the two listeners, each listener's queue (the connection limit, and
          one for the overflow it closes) and `descriptor_reserve`, so the queue no longer
          lets EMFILE reach accept. `uring_multishot_test` "a queue of `limit` connections
          needs `limit` descriptors, and one more for the connection it closes as
          overflow, or the kernel ends the request" (with one fewer, EMFILE ends the
          request); `hello_web_linux`'s refusal names `3 * connections + 68`. The
          alternative, a queue that cancels its request when full (so the kernel's backlog
          holds the rest and no descriptor is taken) and rearms as it drains, was not
          chosen: it costs a cancel and a submission at each fill, and the reservation's
          arithmetic is exact for the bound the queue already has.
  - [x] One shared accept loop instead of six hand-written ones (http's `serve_with`,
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
        `async_io_accept_gate_test.cpp` (8 cases in `async_io_test`),
        `http_accept_integration_test` (EMFILE on real io_uring sockets: the loop waits,
        the backlog's connection is served once one ends, one error counted).
    - [x] Admission is a policy: `io::accept_loop` (`accept_loop.hpp`) is the one loop,
          over an `accept_policy` (`admit` takes the stream or refuses it) or a
          `replying_policy` (a refusal's reply written under its timeout first): http's
          serve (the busy 503), http2's server, web-host's `bulk.hpp` and both
          `https_server` loops (the HTTPS budget), and `examples/https` (the slots). The
          policies are trivially copyable and `admit` is always inlined, loops awaited at
          their call sites so their frames are elided. Tests: http_failure_test's busy
          503 cases, host_https_reason_test's two frame-refusal cases, https_sim's "a
          connection with no slot free is closed at once and counted",
          http_accept_integration_test (EMFILE). Footprint against 898629775 (.text):
          kvm-x86_64 hello_minimal -80, hello_web_events -48, hello_web -64; qemu-aarch64
          hello_minimal +0 (.rodata +8).
    - [x] A connection whose descriptor close is deferred (operations still in the
          kernel) no longer wakes the loop early: `ring::descriptor_freed()` fires at each
          close the ring makes, the deferred one included, and `accept_loop` waits on the
          listener's `descriptor_freed()` where it has one (`io::descriptor_wake`; the
          native stack and the simulator keep the connection's end). Tests:
          uring_descriptor_test "descriptor_freed fires when a deferred close closes the
          descriptor, not at close()", async_io_test's accept-gate case for a wake token.
      - [x] Loop-level cases in `http_accept_integration_test`: "a connection whose close
            waits for its read wakes the loop at the descriptor's close, not at the
            connection's end" (an idle connection ended by a 50 ms `idle_timeout`, its
            stream's close held past the connection's end by a test stream whose close
            the case releases, so a loop woken at the connection's end fails its accept a
            second time) kills `descriptor_wake` returning `gate.connection_ends()`; "over
            a listener without descriptor_freed the loop wakes at a connection's end" (a
            listener wrapper without the token) kills http's `connection_ended()` call,
            no longer an expected survivor. The suggested idle client alone does not
            defer the close: over uring's legacy and exchange streams the server's read
            ends at its cancellation's completion, so nothing of the descriptor is in the
            kernel at the close, and the mutant survived it (measured: the descriptor was
            free when the connection's end was first seen). The held close stands for an
            operation still in the kernel at the close, which uring's own
            `uring_descriptor_test` cases make.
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

## The contract, before HTTP/3

Adopted ahead of phase 11's HTTP/3, so HTTP/3 is written once on the contract that
stands (the owner, 2026-12-17).

- From phase 12h, The I/O path (the owner, 2026-12-17):
  - [x] The contract as accepted, across the simulator, `uring` and the native stack
        (GAP-28, GAP-30; decision 0119). Existing current APIs are retained; adoption
        requirements below remain M5 work before HTTP/3. Ticked (the lead, 2026-12-24):
        every sub-item below is done or closed.
    - [x] Reject the tokenless bridge: preserved full legacy comparison fails local
      pending-read cancellation; compatible subsets never establish full compatibility.
    - [x] Implement optional source-bound READ over selected fixed/paged sources and
      the B-to-stream adapter (decision 0120): queued release/recovery acquisition,
      no timed retry/spin/exhaustion refusal, local cancellation and terminal ownership.
      Shared actual Linux/native/sim fixed+paged lifecycle proofs pass GCC/Clang/ASan;
      strict unselected fixed/paged witnesses have zero measured allocated/symbol delta.
      Full pools/async-io gates pass. [Evidence and selected costs](../adhoc/m5-source-wait-cost.md).
    - [x] Bind sources at composition roots and migrate actual source-bound callers:
      superseded by decision 0124 (the owner, 2026-12-21); the waiting sources are
      removed by L1 ("Resources grow; exhaustion fails at once"), not bound further.
      What was built is recorded below.
      - [x] Preserve selected exchange-native source capability through Linux provided
        rings and simulated exchange ends (decision 0121). Actual fixed/paged endpoints
        share release/recovery, cancellation, close, multiple-waiter and successful
        data-drop/reuse proof on GCC/Clang/ASan. Strict default allocated/symbol cost
        remains zero; all three changed component gates pass. This selects typed
        fixture callers, not production HTTP/application roots. [Evidence and costs](../adhoc/m5-exchange-source-cost.md).
      - [x] Bind native operation-slot/SQE availability to selected blocking-source
        observation without idle source polling (decision 0121). Actual TCP/NOP
        slot/SQE pressure, both buffer/capacity orderings, active progress, cancel/close,
        two waiters through exec::run(binding), idle entry, unrelated CQEs and custom
        native waiters pass GCC/Clang/ASan. Eight focused mutation proofs and the
        complete uring gate pass. No additional inactive allocated cost: headline
        sections/symbol bytes unchanged; Clang HTTP unwind shrinks four bytes with
        two zero-size label renames. [Proof and costs](../adhoc/m5-native-capacity-cost.md).
      - [x] The HTTP server waits for its request and response buffers when its stream
        carries their sources (decision 0122): `serve_sources`, with `http_hello_exchange`
        as its Linux root. Recovery, deadlines, stop, detached bodies and reuse pass over
        simulated streams, the native stack and io_uring, with fixed and refusing paged
        pools; pulling and mixed handlers, a held pipelined response's own time, the 503
        over the connection limit and bytes accepted at the deadline over simulated and
        scripted streams. The ordinary server's symbols and frames are unchanged.
        [Costs and tests](../adhoc/m5-http-source-cost.md).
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
          - [x] Such a status now outranks a failed request body's own status (400, 408,
            413, 431, 503): the client gets 500 and `bad_requests` is not counted, as
            already when the handler had flushed. Tested; the owner may prefer the body's.
            Closed without the change (the lead, 2026-12-24): the 500 is kept; the
            handler's invalid status is a server fault, reported truthfully and counted
            in `invalid_status`. The alternative was the body's own 4xx or 503, counted in
            `bad_requests`, which would hide the handler's fault.
      - [x] An application asks its web host to wait for HTTP buffers: `web::buffer_waits`,
        off by default, on the Linux, UEFI and simulated hosts, for HTTP/1.1 over TCP and
        TLS (decision 0123). `web_app_linux` and `web_app_linux_tls` select it. Recovery
        for both pools, a request's wait run out and the stalled upload's 408 pass in the
        twin, on Linux and in a UEFI image under QEMU. An image without the option is
        unchanged. [Costs and tests](../adhoc/m5-app-source-cost.md).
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

## IPv6 on the hosted sockets

- [x] IPv6 on the hosted sockets: `uring`'s TCP and UDP over `sockaddr_in6`. The Linux
      composition lags the no-OS one there, and the three-implementations rule is unmet
      for IPv6 streams and datagrams (GAP-29). `vtr/uring/net6.hpp`: `tcp6_stream`,
      `tcp6_listener`, `connect` and `udp6_socket`, dual-stack as the native stack's
      (`IPV6_V6ONLY` off whatever `net.ipv6.bindv6only` says, IPv4 peers mapped, the
      destination from `IPV6_PKTINFO`); `uring_ipv6_test` runs the stream and datagram
      contracts over ::1 and over IPv4 through them (the native stack and the simulator
      pass the same suites), mutations in `uring`'s `tests/mutations.json`.

Verdict: decision 0119 supersedes 0053/0054. The implementation requirements above
remain open; this is not phase or M5 completion.

Exit criteria: the verdict is recorded, the contract as accepted is implemented across
the simulator, `uring` and the native stack before HTTP/3, and IPv6 on the hosted
sockets is implemented. Buffer rings on by default and multishot receive are 12h's
(M6); the other backends are
[phase 11c](../phase-11c-io-backends.md) (epoll) and 13g (the Windows backends).
