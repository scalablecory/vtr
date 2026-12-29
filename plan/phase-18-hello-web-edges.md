# Phase 18: hello-web's edges

*Milestone numbers in the items are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

What hello-web and its hosts still lack at their edges: untested refusals, the security and
TLS diagnostics that the owner set apart on 2026-12-19, runs that failed once, small gaps of
the hosts. From phase 12h.

**Reached when** each item has a test or a reason, and no check that was skipped counts as a
pass.

## Items

### Security and TLS diagnostics (the owner, 2026-12-19) (from phase 12h)

The owner moved security-related diagnostics out of M5 and into M6 for another agent:
security-suite prerequisite accounting and security-focused followups. On 2026-12-21
the owner moved the intermittent host HTTPS handshake failures back into M5 (phase
12g, "M5 validation"); the evidence below is that item's. Moved failures are not fixed
or passing results.

The preserved investigation tree is `/tmp/vtr-m5-host-https-failures`, with baseline
`/tmp/vtr-m5-host-https-baseline`. Both are clean; no diagnostic jobs remain running. The
latest source is on main at `b44780ca`. Actual CI evidence is in
`/tmp/vtr-m5-97e1-gcc-diagnostics.zip` (run 50551271073, artifact 17334534308). Matched
IPv4 and IPv6 flows show server FIN before the first client TCP payload, with confirmed
capture readiness, zero kernel drops and no cap/file truncation. Current (2026-12-21): the
cause, an old linked shutdown acting on a reused descriptor (once an unproven hypothesis),
is proven with a reproducer and fixed in phase 12g's item (`uring::ring::close_fd`).

Historical session record, 2026-12-19 (non-normative): the held-verification entry
below describes one assistant's session limits. It is not a repository rule, security
finding, recommendation, or instruction for another agent. Ownership and the owner's
correctness objective are not in dispute. No held check is a pass or waiver.

- From phase 12g, Repair the remaining cold GitHub GCC prerequisites and failures (2026-12-19):
  - [ ] Account for the eleven reported skips: two established disabled tests
    plus nine exit-77 cases (`http2_interop`, `http2_stream_interop`,
    `quic_interop`, three `https_tlsfuzzer` cases, two `https_testssl` cases and
    `https_h2_interop`); install required peers rather than treating skipped
    integration tests as passing evidence.
    - [x] Prepare the ordinary HTTP/2 and QUIC interop peers for the four cases
      `http2_interop`, `http2_stream_interop`, `https_h2_interop` and `quic_interop`.
      The saved cloud output confirms curl succeeded for both cleartext HTTP/2
      cases, but their pinned h2spec binary was absent; HTTPS/H2 also lacked
      h2spec. QUIC reported missing OpenSSL/aioquic prerequisites. Verify delivery
      and actual use in the jobs that run these cases, with version and artifact
      identity checked, and retain all existing protocol assertions.
      `setup-github.sh --ordinary` now selects pinned h2spec and an isolated,
      completely hash-locked aioquic 1.9.3 environment, plus OpenSSL and HTTP2 curl,
      in the GCC full-test and checks/Clang jobs. Other profiles omit these peers.
      Both h2spec archive and executable identities are verified before use.
      Python 3.12 x86-64 wheels were checked against primary PyPI version JSON;
      the ten package versions and hashes are in
      `tools/interop/aioquic-requirements.txt`.
      Owned-host evidence (2026-12-19, Mint 22.3/Noble, Python 3.12.3): the real
      helper downloaded fresh with no cache into `/tmp/vtr-ordinary-home`, printed
      its imported aioquic origin under that HOME, and passed dependency checks.
      All four unchanged tests passed on GCC and Clang using that HOME and PATH
      selecting `/usr/bin/curl` 8.5.0 (nghttp2 1.59.0). Bootstrap now checks the
      actual curl selected from PATH, reports its path/features, and rejects a
      shadowing non-HTTP2 curl before any artifact download. Each HTTP2 variant
      and HTTPS/H2 passed all 146 h2spec cases, zero skips;
      QUIC passed all 16 original checks, payloads, ALPN, resumption, HRR and Retry.
      Rerun seconds (GCC/Clang): HTTP2 0.47/0.44, streaming 0.47/0.40,
      HTTPS/H2 5.48/5.04, QUIC 5.74/5.52. Complete direct outputs remain in
      `build/logs/<preset>-test-<test>.log` in the worker tree.
      Fixture evidence separately covers all 16 setup flag combinations, profile
      omission and fail-fast, missing/wrong artifacts, install/import failures and
      actual isolated import origins. Eight ordinary-peer mutations and 21 related
      cold-prerequisite/GitHub mutations were killed.
      - [x] Verify actual use of all four peers on new GitHub GCC and checks/Clang
        jobs after push. JUnit in run 50514331889 proves all four cases ran and
        passed on both compilers: HTTP2 0.39/0.27 s, streaming 0.33/0.28 s,
        HTTPS/H2 3.73/3.52 s, QUIC 8.62/7.49 s (GCC/Clang). Each h2spec run
        reports 146/146, zero skips or failures. Both overall jobs failed on
        `hello_web_linux`; other skips and full-tier validation remain open.
- From phase 12g, Session execution record, 2026-12-19 (non-normative):
  - [ ] Verification held by this assistant in this session only:
    - [ ] The `test-tls13-minerva` invocation selected by
      `examples/https/tlsfuzzer_test.py` was held under this assistant's execution
      constraints. No result or general determination about the suite is claimed.
    - [ ] The vulnerability-scan invocation in `https_testssl_2`
      (`examples/https/testssl_test.py`, part 2's `-U` selection) was held under the
      same session constraint. No result or general determination is claimed.

- [ ] The additional native HTTP heap-frame ASan late-EOF probe deferred at the
  2026-12-19 worker handoff remains unexecuted after an automatic flag terminated
  that worker. The flag identified
  no command or technical finding. The unfinished local patch is preserved as
  `/tmp/vtr-m5-deferred-late-eof-20261219.patch`; the remaining M5 work continued
  with one replacement worker. This is a dated, non-normative session execution
  record, not a standing repository instruction or a determination that the task
  is unsafe. No passing result or lifetime-safety proof is claimed. The event is
  recorded in
  [decisions and risks](decisions-and-risks.md#session-execution-record-non-normative).

- [ ] Complete review and integration of the additional HTTP frame-budget
  mutation #54 repair deferred during the 2026-12-19 worker handoff. The original
  256-byte perturbation stayed below the unchanged frame cap. The uncommitted
  2,048-byte replacement and completed preliminary logs are preserved in
  `/tmp/vtr-m5-native-http-close-preflight` and
  `/tmp/vtr-m5-native-http-measurements`; do not claim final coverage from them.
  This is a non-normative session execution record after an unexplained automatic
  flag, not a security finding or ongoing repository instruction. The remaining
  M5 work continues. See
  [the event record](decisions-and-risks.md#session-execution-record-non-normative).

### Hardware and console (from phase 12h)

M5 leftovers that neither block the dashboard nor add a feature (the owner, 2026-12-22), here
and in the sections after it.

- From phase 12g, LOG-3: the images' serial console polls the UART per byte, about 9 ms a line and 70 ms a drain batch at 115,200 baud on hardware (the owner, 2026-12-22):
  - [ ] No image test prints while a paced line is half out: the HAL's
        newline before a print (`write` and `vprint` ending the open line) is
        shown by the log's UART model alone.
  - [ ] The pacing assumes 115,200 baud: COM1 is set to it, but on AArch64
        the firmware chose the PL011's rate, which nothing reads back.
- From phase 12g, The option web::ipv6{} (the owner, 2026-12-22):
  - [ ] The stable secret is drawn per boot on UEFI (no storage), so the SLAAC
        address changes at each boot (RFC 7217 wants it stable per network).

### Diagnostics and repeat runs (from phase 12h)

- From phase 12g, Cause and fix (2026-12-21) (the owner, 2026-12-22):
  - [ ] Run 50517300611's `hello_web_mdns_linux_conflict` failure began with the
    client's alert 50 (decode_error), which a stray shutdown does not explain; not
    reproduced (its EOF form was: 4 and 5 of 35 runs before the fix on 6.14).
- From phase 12g, hello_web_qemu on kvm-x86_64 passes 20 runs in 20 (it failed 2 in 20, both on the ~-stamped GET /now line) (the owner, 2026-12-22):
  - [ ] The mDNS and screendump failures did not recur in 40 kvm-x86_64 runs and 10
    qemu-aarch64 runs, so their causes (the ULA added in the same change as another
    address; a line printed but not yet painted, or the offset change above) are
    read from the code, not a kept log. qemu-aarch64 passed 10 runs in 10.
- From phase 12g, hello_web_qemu no longer loses the mDNS address line ula_advertised looks for (the owner, 2026-12-22):
  - [ ] `hello_web_qemu` on qemu-aarch64 timed out at its 120 s limit twice in a
    row through `check.py test` with both changes in, printing nothing (ctest
    keeps a timed-out test's output). The next six runs passed in 20 to 22 s:
    one run directly, one under `ctest -V`, four through `check.py test`. Main's
    last run passed in 21.8 s. Cause not found. The next timeout needs its
    console; the test prints it only when it fails itself, not when ctest kills it.
- From phase 12g, Run in a browser (the owner, 2026-12-22):
  - [ ] The screenshot's stability charts hold one averaging time (64 s), a lone
    point each: the first estimate needs three polls (the panels filled 190 s after
    the console traffic), and each further octave doubles that. The x axis then
    reads "tau 64 s … 65 s". A chart worth showing needs a run of about ten
    minutes, or a lab NTP poll below the image's 64 s minimum.
- From phase 12g, m1_sim_week runs under ASan at a smaller size through the twin's existing sanitized knob (the owner, 2026-12-22):
  - [ ] Not measured at the gate's load (the 2026-12-19 96.63 s was at a component gate's
    load); the next gate of `web-app` on linux-asan records it.

### Small edges (from phase 12h)

- From phase 11b, L3. A coroutine frame that cannot be allocated fails its spawn, not the process (the owner, 2026-12-22):
  - [ ] Untested: a starter's refusal (`executor::spawn`'s and `task_scope::spawn`'s
        false, `make_detached`'s null; the default pool cannot be made to refuse in a
        test), `run_tls`'s catch of a refusal after the handshake, and a refusal of
        `quiesce`'s frame after it (which still escapes). `frame_refusals` is not in
        `/stats`.
  - [ ] An HTTP/2 awaited handler's refused frame is a 503 (`no_frame`, which predates
        L3), untested: `stream_run` takes its frame from the default pool only. (A
        refused connection frame closes by design: no connection state exists to send
        SETTINGS or a stream's 503 from.)
  - [ ] Spawns not converted, where a refused frame still throws through the spawning
        coroutine into the detached starter's panic: web_host `bulk.hpp`'s sessions
        (test services), `examples/https/https_app.hpp`'s `serve_one`, the hosts'
        service spawns at start (mDNS, NTP, DHCP, the log drain: once, not per request).
- From phase 11b, One shared accept loop instead of six hand-written ones (http's serve_with, http2's server, web-host bulk.hpp, detail/https_server.hpp twice, the UEFI host, examples/https/https_app.hpp) (the owner, 2026-12-22):
  - [ ] The hosts' start-up service spawns are not converted to `spawn_started`.
- From phase 11b, L4. HTTP bodies and responses beyond one buffer (the owner, 2026-12-22):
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
- From phase 11b, L1. Buffer waiting removed (decisions 0120, 0122, 0123 and 0121's waits, superseded by 0124) (the owner, 2026-12-22):
  - [ ] The mDNS responder pauses before re-taking its receive lease after a thrown
        receive failure (the lease went back in the unwinding); with none, `run()` ends,
        counted. `examples/https/https_app.hpp`'s `accept_errors` count has no test.
- From phase 11b, The prototype (the owner, 2026-12-22):
  - [ ] A ring destroyed while an `fd_handle` or exchange stream still refers to it is a
        contract violation that only ASan finds, and only when the ring's frame fits
        ASan's fake stack (the Linux host's HTTPS listener outlived `run_with`'s ring
        until 7f0721efb; the old 1024-slot inline table hid it). `~ring` panics while any
        remain (a count of live handles and streams), so the defect fails on every
        compiler; that changes uring's contract, so decide it with its cost.
- From phase 12g, The route (items 2, 3, 5, 6) (the owner, 2026-12-22):
  - [ ] An events route's path is literal (no captures, no predicates); an escaped
    spelling of it is answered 404 by its stand-in handler rather than streamed.
  - [ ] Handlers that `co_yield` events (the owner, 2026-12-17), beside
    `event_writer::send()`: an events handler's task type whose `yield_value` sends
    the event (it calls `send()` behind the scenes and suspends until the send
    completes, so back-pressure holds), and which also allows `co_await` in the same
    handler (a timer, a fetch, a queue between events). An amendment to 0117 first,
    settling:
    - the task type (a `web::event_task`, or `handler_task` grown to yield) and
      what a yield takes: a string as `data`, or an `event` with name, id and
      retry, or the handler's own type formatted through its JSON mapping;
    - how the client's leaving ends it: the next yield or await returns at once and
      the coroutine is destroyed at its next suspension, its frame from the
      request's arena as `handler_task`'s;
    - errors: a throw between yields ends the stream (no status line to change
      after the head) and is counted; `stop()` stays for a handler that polls;
    - the cost: a table without a yielding handler carries none of it (a footprint
      gate), and the frame is measured against the `send()` form.
    Tests: a handler that awaits a timer between yields, a client that leaves
    mid-stream, a throw after the first event, on HTTP/1.1 and HTTP/2; mutation
    entries. The dashboard's `/log` handler is written this way if it reads better.
- From phase 12g, T6. Causes (0107 item 8) (the owner, 2026-12-22):
  - [ ] The panic prints no exception's trace, so it walks no causes: an exception
        escaping a detached task panics with its type alone (`escaped_detached`
        in `vtr/coro/detached.hpp`), and the platform's panic walks only its own
        stack. Suggested fix: make `escaped_detached` an out-of-line function in
        coro's library that throw-trace's capture wraps (as it wraps
        `vtr_coro_keep_exception`), printing the trace and each cause; a program
        without the capture keeps its call as it is, and `hello_minimal` must stay
        +0 (`footprint.py diff --symbols`).
- From phase 12g, The Linux process and the twin name a coroutine's frames (the owner, 2026-12-22):
  - [ ] GCC 14 builds name `vtr::web::run<...>` on the Linux page as
    `int vtr::web::run<...>(store&&, vtr::web::tls_identity&&, ...` cut at 255
    bytes: `trace_names.py`'s short name keeps the return type and the parameters
    for that symbol (seen in hello_web's trace on linux-gcc; Clang's builds and
    the images are not affected).
- From phase 12g, The hosts' mDNS ready line follows a rename (the owner, 2026-12-22):
  - [ ] The web-app's fresh ready line after a rename (`rpi_app.hpp`,
    `kernel.cpp`) has no test: no test of those images holds their name with a
    rival, and the web-app twin has no `on_mdns_state`.
- From phase 12g, The UEFI hosts start the wall clock about ten years from real time (the first step is 314,104,570 s) (the owner, 2026-12-22):
  - [ ] The Linux host still starts its clock at the leap table's last
        change (a first step of years): it could seed from
        CLOCK_REALTIME the same way.
- From phase 12g, The hosts' events through it (the bullet above) (the owner, 2026-12-22):
  - [ ] The Linux host logs no address (it has no DHCP); the level is chosen at
        compile time only (`event_log_at<level>`).
- From phase 12g, TLS handshake lines tested end to end (the owner, 2026-12-22):
  - [ ] The line names no server name: the hosts' TLS servers configure no
        names (they accept any), and `tls::server` keeps only a configured
        one, so the name the client sent is not available after its
        ClientHello.
  - [ ] `sim/events_twin_test.cpp` copies the HTTPS twin's client helpers
        (marked "mirrored in"): move them to a shared test header.
- From phase 12g, The DNS and TLS hooks are static (the owner, 2026-12-22):
  - [ ] The fetcher's resolver keeps a run-time `dns_hook` (handlers name
        `web::fetcher`'s type, so it cannot depend on the options): a
        program that fetches without the log pays a null check per lookup.
        Neither hello-web image fetches.
- From phase 12g, The Linux host has no mDNS or test-services part (its headers refuse them); hello_web_mdns builds for UEFI and the twin only (the owner, 2026-12-22):
  - [ ] An IPv6-only Linux host finds no interface without `--interface` (only
    /proc/net/route, IPv4, is read for the default route).
  - [ ] With `web::ipv6` the socket is dual-stack, and while avahi runs the kernel gives
    an IPv4 unicast datagram to avahi's IPv4 socket: a unicast query to the host's IPv4
    address (RFC 6762 5.5) goes unanswered (web-host README, Known hazards).
  - [ ] The test-services refusal takes its reason from `errno` after uring's throw
    (the failure carries no errno): a uring listen that reports its errno would make
    it exact.
- From phase 12g, tests/hello-minimal (minimal.cpp, hello_minimal on the Linux and UEFI hosts) (the owner, 2026-12-22):
  - [ ] `h3` and `json` gates: with (d)'s HTTP/3 and (a)'s JSON, which add them.
- From phase 12g, The options web::h2{} (ALPN h2 on TCP 443) and web::h3{} (QUIC on UDP 443, ALPN h3), each requiring web::https (decision 0108, items 14 and 15); https_server dispatches on alpn() (the owner, 2026-12-22):
  - [ ] `examples/https` still keeps its own copy of the TLS slots for HTTP/2; retire
    it onto `https_server` with `h1_h2` (the item below).
    - [ ] It cannot retire today (the owner to decide): it is the libraries composed
      by hand (`http`, `http2`, `tls`, `tls-stream`, `uring`; no `web` or `web-host`)
      and the server tlsfuzzer, testssl.sh and h2spec run against, and it needs what
      `https_server` lacks: session tickets (`--tickets`, tlsfuzzer's resumption
      scripts), a slot count of its own (`--connections N`, the HTTP/2 build's 16
      slots for h2spec), TLS without the plain listener, and the TLS client
      (`https get`, the self test, the twin's client). It could retire once
      `https_server` takes ticket keys and a slot count and can serve TLS alone, and
      the client moves to an example of its own; or once the suites run against
      `hello_web_https` and the example is reduced to the client. Its HTTP/2 now
      shares its connection pool (the `h2_request_buffers` item under "No fixed cache
      of frame buffers"); the README's "Why this is not `web_host::https_server`" says
      the same.
  - [ ] The web host does not use TLS session tickets (WR-S6, S to M; from the
    whole-repository review, placed by the lead 2026-12-23):
    `platforms/web-host/README.md`, "TLS session tickets". Smaller than the review
    thought: with 12k's item 6 a resumed handshake costs the server 325 us against 410 for
    a full one (measured, `tls`'s README), since X25519 stays. It spares the client a
    chain and a verification, 1.14 ms against 0.30. `https_server` taking ticket keys is
    also what the item above needs.
- From phase 12g, A streaming handler's throw before its head is answered by its failure_response (decision 0105 item 1, amended), as the buffered and awaited kinds' are, on HTTP/1.1 (http_failure_test, http_entries_test) and at HTTP/2's per-stream boundary (http2_streaming_test; http2_awaited_test already covered the awaited kind) (the owner, 2026-12-22):
  - [ ] With no response buffer free, or an answer that forwards a body, the bare 500
    stands (HTTP/2 also after `abort()`); on HTTP/1.1 with no buffer free at all the
    bare 500 finds none either and the connection closes unanswered. HTTP/1.1 answers
    `abort()` followed by a throw (head unsent) with the 500 or the page, HTTP/2 resets:
    the two protocols differ there, as before this change.
- From phase 12g, the DHCP client's frames for a host that is not a broadcast_host:
  - [ ] The client's frames grow with it for a host that is not a
        `broadcast_host`: `dhcp_cost`'s peak is 1696 bytes with Clang
        (1616 before, +80), 2328 with GCC as before. Not looked into: the
        send's awaiter is one type either way.
- From phase 12g, hello-web's mutation entries not yet rerun at this code:
  - [ ] Rerun the older entries of examples/hello-web/tests/mutations.json (the NTP,
    event-log and IPv6 ones, about 45) that `mutate.py --spec ... --since main`
    selected only because the twin's sources changed; the fold reran the 34 whose
    test or file it changed. The https credentials and mDNS-rename work adds 60 more
    whose files it changed (56 in hello-web's spec, 52 linux-gcc and 4 kvm-x86_64; 4
    in web-app's, kvm-x86_64), not rerun: `--since main` selected 235 (about 5.3 h).
  - [ ] Rerun `examples/hello-web/tests/mutations.json` over the entries whose file or
    oracle these changes touched: `--since main` selected all 136 (about 2.8 h, 37 of
    them on QEMU), since hello.cpp and the web-host headers feed every oracle. The 22
    entries this work added ran (18 killed, 4 expected survivors); the other 114 did
    not. Split the run by `--match` into jobs under the outer tier's budget, or run
    it in a quiet window.
- From phase 12g, a burst of SYNs to a neighbour the client has no entry for:
  - [ ] A burst of SYNs to a server the client has no neighbour entry for waits for
        ARP, and the client's queue drops those past it, so they come a second later
        with the SYN's retransmission (24 at once from a cold cache: 16 together, 8
        at 1 s). The case warms the cache first; the native stack's neighbour queue
        and its fixed `accept_backlog` of 8 (netstack's, a compile-time ceiling) are
        netstack's to revisit.
- From phase 12g, the pictures' retake at a quiet end:
  - [ ] The end load (7.75) was another job's, arrived during the run; the guest's
        own busy share on the status bar is its core's, but a retake at a quiet end
        would make the record cleaner.
- From phase 12g, the console line for an invalid option:
  - [ ] The console line for an option that is not valid is printed by no
        test: no image is built with such an option (the queue it builds,
        none, is tested hosted).
- From phase 12g, a screendump during a frame's copy pass:
  - [ ] A screendump during that copy pass can still mix two frames (GOP's
        framebuffer has no page flip); the pass is a few row copies long, against
        the whole frame's drawing before. Not reproduced either way: the next
        retake's frames are read for it.
- From phase 12g, T3's measured regression:
  - [ ] Measured regression, M6 performance work (phase 13's perf milestone): every
        task await costs 29 instructions more with the option on, the default on
        Linux and on the kvm-x86_64, kvm-x86_64-1core, qemu-aarch64 and
        qemu-aarch64-kernel images. Instructions per operation (`insn.py`,
        linux-clang, off against on):

        | benchmark | off | on |
        |---|---|---|
        | coro create+await+destroy child (default pool) | 48.1 | 77.1 |
        | coro chain of 8 awaits, the leaf returns | 1861.2 | 1963.2 |
        | coro chain of 8, the leaf throws | 177249.7 | 177272.7 |
        | http client sequential | 3443.2 | 3742.2 |
        | http client pipelined, one coroutine | 4959.2 | 5515.2 |
        | http client pipelined, eight coroutines | 4539.0 | 5058.4 |

        Wall time, ns/op (`tools/bench/collect.py --ab`, 5 runs, fastest median;
        Intel Core i7-4810MQ, 8 hardware threads, not pinned, clang 20 optimized;
        under the lock, 1-minute load 0.95 to 0.99):

        | benchmark | off | on | on/off |
        |---|---|---|---|
        | coro chain of 8 awaits, the leaf returns | 162.9 | 173.6 | 1.066 |
        | coro chain of 8, the leaf throws | 17321.9 | 17171.2 | 0.991 |
        | coro create+await+destroy child (default pool) | 5.3 | 10.0 | 1.876 |
        | coro create+await+destroy child (single-instance pool) | 5.3 | 9.9 | 1.859 |
        | http client sequential | 353.6 | 413.1 | 1.168 |
        | http client pipelined, one coroutine | 560.2 | 621.1 | 1.109 |
        | http client pipelined, eight coroutines | 510.1 | 573.6 | 1.124 |

        Claude's reading: the +4.7 ns an await costs, more than 29 instructions
        take, comes from the dependent store and load through the TLS slot (each
        enter reads what the leave before it wrote). Tried: a start and a task's
        resume set the current frame without testing it (`async_enter_left`): 81.1
        to 77.1 instructions, kept; folding leave and enter into one hand-over at
        the await and at the task's end: 82.1, reverted; a global in place of the
        `thread_local`: about one instruction an access, refused, since one build
        holds threaded programs; the site from the awaiter's own return address
        without `vtr_async_await`: not possible in portable code
        (`__builtin_return_address(0)` there is the resume's caller, labels as
        values stop inlining, inline assembly is barred).
- From phase 12g, what a live operation waits on:
  - [ ] `zoned_sink` grows 40 bytes a line for the wait, whether a program's log
        writes waits or not. The alternative, as for the corner pointer: a
        `[[no_unique_address]]` member chosen by the feature, which would need
        the sink to be a template over it.
  - [ ] `hello_web_qemu`'s BootWatch relies on /log's ring still holding the
        boot's lines when it connects, after the lease. One slower lease or more
        NTP traffic before it removes that margin, at any ring size. The test
        should read the boot lines as they happen, or the feed should keep them.
  - [ ] A response sent through TLS tells no TCP send wait: the sealing
        path passes no connection to `say_sending`.
  - [ ] "peer's window" and its end are tested in `hello_web_delivery`
        alone. In the twin the server's last write finds the window open
        on every run of the paused-reader sweep, so its wait is for
        acknowledgments.
  - [ ] A dual-stack fetch (`web::fetcher6`) passes no watch to its
        connect.
  - [ ] `send_wait_of` (netstack `stack_streams.cpp`) names a wait by the
        timer armed. No test reaches a closed window with the
        retransmission timer armed (told "acknowledgment") or with neither
        timer armed (told "peer's window" with no deadline). Its mutant
        proves only the persist case.
  - [ ] The record wait names no amount: its bytes held and the record's
        length would be stale for the later records of a bulk upload, which
        tells one wait. A per-record amount would need one record per TLS
        record.
  - [ ] NTP's poll: no wait row. A live operation per association would add rows
        to the first screen. The alternative is ntp reporting its due time on
        `queried`.
  - [ ] The fetcher's lookups (through `dns_hook`) report no waits; neither
        does a TCP retry of a truncated DNS answer.
  - [ ] The Linux host's NTP lookups (`reported_resolver`) take the same watch.
        No test reads them from /log.
