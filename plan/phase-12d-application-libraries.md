# Phase 12d: Application libraries

Split from phase 12 (the owner, 2026-12-13). It is part of M5. `web`'s routing, up to
and including coroutine handlers, has priority (the owner, 2026-12-13): it runs right
after 13h and 13j's E1 to E8, ahead of `compress` and `json` (`PLAN.md`). `web`'s static files
are the first application that uses phase 12's storage.

- [ ] `compress`: inflate first (a client must accept what servers send), deflate
      after, Zstandard later. It is streaming, bounded and freestanding, fuzzed, and
      benchmarked against zlib-ng and libdeflate. HTTP content coding and WebSocket
      permessage-deflate are separate adapter targets. The area needs a decision record
      (GAP-9).
- [ ] `json`: a streaming reader and writer that don't allocate (RFC 8259), useful
      without HTTP, benchmarked (GAP-10).
- [ ] `web`: the high-level framework (routing, middleware, service lifecycle). Each of
      these is a separate target (GAP-10). The design is `research/web-minimal-api.md`.
      The acceptance example is the owner's (2026-12-13): a one-screen REST hello world
      (about 30 lines, its section 5) that builds as a Linux process and as a bootable
      image, boots on QEMU in ctest, and answers a request. It includes an async handler
      (the owner, 2026-12-13): a named coroutine handler that awaits real I/O before it
      answers, to show what a realistic request looks like. It fetches the current time
      from a web server through the `http` client (the owner, 2026-12-13): an HTTP GET to
      a configured upstream, whose answer (its body, or its `Date` header) the handler
      returns. The upstream is configured by name and resolved through DNS (the owner,
      2026-12-13), with `dns`'s resolver asking the server the host learned: DHCP's
      option 6 on the native hosts, the system's resolver configuration on the Linux
      host. The host wires the resolver into what the handler sees, so the
      application file names a host and never an address. In ctest the upstream is a
      server the test provides, under a name the test's DNS answers (dnsmasq in the
      QEMU lab, a simulated DNS server in the simulated host); on a real network it can
      be any web server. A name that does not resolve answers 502, and a resolver
      timeout 504, both as values and both tested.
      Its timeout and the upstream's failure are handled and shown (a 502 or 504 as a
      value). The QEMU test and the simulated host both exercise it, the failure
      included. In order:
  - [x] URI parsing and normalization as a public API (RFC 3986), fuzzed. Routing uses
    it, never its own decoder (S to M). `libraries/net/uri` (decision 0100): parsing of
    every reference and request-target form, percent-decoding that refuses invalid
    escapes, path segments and query parameters, dot removal, resolution and
    normalization into the caller's arena. Evidence: `uri_test`, `uri_resolve_test`
    (every example of RFC 3986 5.4.1 and 5.4.2, and Go's `net/url`
    resolveReferenceTests), `uri_fuzz` (seeds in `fuzz/corpus`), `uri_bench`,
    `uri_footprint`, `tests/mutations.json`.
    - [ ] A compliance matrix for RFC 3986 (`research/protocols/standards.md` says "no
      matrix yet").
    - [ ] The benchmark's numbers on a quiet machine (the README has none).
    - [ ] `http`'s own request-target checks (`check_target` and `valid_host` in
      `libraries/net/http/src/parser.cpp`) duplicate `uri::parse_target`; switching
      them adds an `http` to `uri` dependency and moves a hot path, so it waits for a
      measured comparison (the URI self-review, 2026-12-14): `http_bench`'s request parse
      and `benchmarks/compare/http-parser` with each, quiet machine, both compilers;
      switch if within about 2%, every target refused today still refused over the
      `http_parser_fuzz` corpus, `http_footprint` growing by no more than uri's size,
      and the dependency recorded in `rules.json` and `libraries/net/README.md`.
    - [x] An adversarial review of `uri`: `plan/reviews/2026-12-14-uri.md`, repros in
      `plan/reviews/2026-12-14-uri.patch` (each a test that fails today).
    - [x] URI-1 (review 2026-12-14-uri): a catch-all binds dot segments, raw and decoded
      from "%2E%2E". `bind_rest` refuses (400) a rest with a "." or ".." segment, raw or
      decoded (decision 0100 item 10). Test: `web_test` "a catch-all never binds a dot
      segment".
    - [x] URI-2: a one-segment text capture binds a decoded '/' and "." or "..". A text
      capture that is "." or ".." or decodes to hold '/' is 400 unless its `from_text`
      type declares `any_bytes` (`web::takes_any_bytes`). Tests: `web_test` "a text
      capture never binds a '/' or a dot segment", `web_bind_test` "a from_text type
      that takes any bytes".
    - [x] URI-3: decoded control bytes (0x00 to 0x1F, 0x7F) are refused in text
      captures and catch-alls (400) and text query values (do not convert), with the
      same opt-out; `bind.hpp` and web's README say so. Tests: `web_test` "a capture
      never binds a NUL", `web_bind_test` "a query value holding a decoded control byte".
    - [x] URI-4: a literal matches an escaped segment only through escapes of unreserved
      characters (`uri::escapes::unreserved`, decision 0100 item 11). Tests: `web_test`
      "a literal's reserved character", `uri_test` "decodes_to compares as it decodes".
    - [x] URI-5: `parse_target` refuses CONNECT with an empty host or port and an http or
      https target without a host (decision 0100 item 12); the port's range and userinfo
      stay the caller's, so the switch item above must still keep `check_target`'s port
      range (1 to 65535) and userinfo refusals. Tests: `uri_test` "CONNECT's
      authority-form needs a host and a port", "an http target with an empty host".
    - [x] URI-6: `request_target::size` and `write` recompose every form; `uri.hpp` says
      authority-form's `ref` is not a reference to recompose. Test: `uri_test` "an
      authority-form target recomposes to the target".
    - [x] URI-7: `uri_test` checks `decodes_to("%zz", "\xff")` and `decode_into` on every
      invalid escape; both mutations in `tests/mutations.json`, killed.
    - [x] URI-8: eleven seeds (every target form, rootless dot rules, https's default
      port, malformed IP literals, a port over range, a bad origin query, query
      parameters, an empty http host); `uri_fuzz` calls `query_params`, `find`,
      `port_number`, `request_target::write` and both `decodes_to` modes.
      - [ ] A gcov replay to confirm the listed lines are now reached (not rerun) and a
        `ci.sh fuzz` run of `uri_fuzz` with the new properties.
    - [x] URI-9: `router.hpp`'s header states what it relies on: its caller refused an
      origin-form target holding bytes outside visible ASCII (`http`, `http2` do);
      decision 0100 item 13.
  - [x] the per-request arena's gaps, before the routing core (S to M; from the arenas
    self-review, 2026-12-13). Decision 0100 items 4 to 9.
    - [x] room for handler allocations: `limits::handler_room` (1024 bytes), added to
      `http::default_arenas` and `http2::default_arenas`. Tests: "the default arenas keep
      handler_room" in `http_entries_test` and `http2_adapter_test`;
    - [x] typed allocation (`make<T>()`, `make_array<T>()`, `copy(string_view)`) on every
      arena handle, trivially destructible types only. Tests: `allocators_arena_test`,
      `allocators_make_refused_*`;
    - [x] a stable object a handler binds by reference: `alloc::arena_handle` (neither
      copied nor moved), in `vtr/allocators/arena_ref.hpp`. Test: "arena_handle is a
      stable object" in `allocators_arena_test`;
      - [x] `web::arena` aliases it when `web` exists (`vtr/web/bind.hpp`). Test: "a
        handler allocates from the request's arena through web::arena" in
        `web_bind_test`.
    - [x] mark and rewind through `arena_ref`, `owned_arena` and `arena_handle`;
      destructors are forbidden (item 4), and an arena that cannot rewind answers
      false. Tests: `allocators_arena_test`;
    - [x] a streaming handler's `body_reader::take_arena(out)`, effective at the body's
      end, with the trailers parsed into the taken arena; nothing taken when the body
      fails or the handler returns or throws first. Tests: the streaming take cases in
      `http_entries_test`;
    - [x] the failing-at-the-k-th-allocation test source in
      `vtr/allocators/testing/arenas.hpp` (`failing_arena`, `test_arenas`), used by
      `http_entries_test` and `http2_adapter_test`; the k-th failure at each allocation
      site of the head and trailers in "a full arena at each allocation site";
  - [x] the routing core (L), after 13h's caller-specified arenas. `libraries/net/web`
    (decision 0101): tables as types, a constexpr trie, the conflict rules, predicates,
    negotiation, bindings, results and refusals. Evidence: `web_test`, `web_bind_test`,
    `web_predicates_test`, `web_refused_0` to `_15` (one per conflict kind and pattern
    error), `web_match_fuzz` (against a reference matcher), `web_footprint`,
    `web_footprint_unused`, `web_footprint_absent`, `web_bench`, `tests/mutations.json`;
    compile time at 10, 50 and 200 routes in the README. As specified below:
    - [x] An adversarial review of `web`: `plan/reviews/2026-12-14-web.md`, repros in
      `plan/reviews/2026-12-14-web.patch` (four tests that fail today, an ASan probe, a
      gcov replay and a mutation probe spec), at main `9e9e1dfa`.
    - [x] WEB-1 (review 2026-12-14-web): a coroutine handler that calls `take_arena()`
      into a local gives the arena back when its body ends, while its frame is still in
      it (heap-use-after-free under ASan); `handler_task.hpp` and the README call that
      use safe. Fixed: the router lends a coroutine handler the arena through a holder
      in the arena (`detail::frame_arena`), which keeps it until the frame ends
      (decision 0102 item 7, proposed); `web_coro_test`, `web_arena_test` (ASan on
      linux-asan).
    - [x] WEB-2: a catch-all binds a path beginning with '/' (`/files//etc/passwd` binds
      `/etc/passwd`), against `bind.hpp`'s "join onto a directory without climbing out";
      '\' is data too. Fixed: a catch-all refuses an empty segment, and a catch-all or
      text capture refuses '\' (decision 0100 item 14, proposed); `web_test`.
    - [x] WEB-3: `basic_fetcher` reports a get's failure as `timed_out` when another get
      of the fetcher timed out meanwhile (the summed `client_stats::timeouts`). Fixed:
      each get counts into its own `client_stats`, summed when it ends; `web_fetch_test`.
    - [x] WEB-4: a peer that drops does not stop the coroutine handler it started; each
      such request holds a connection slot, its arena and a response buffer for the
      route's whole time. Fixed: http's awaited kind reads the connection while a
      bodiless request's handler waits, and end of stream or a failed read requests
      `request::stop()` (decision 0102 item 8, proposed); `http_awaited_test`,
      `web_serve_test`. Text size of `web_app_linux` unchanged (253,079 B).
      - [ ] A request with a body is not watched (a failed read gives the buffer that
            holds the body back to its pool); its handler still runs to its own end.
    - [x] WEB-5: `web_match_fuzz`'s seeds never reach `negotiate.cpp`'s Accept parser
      (no `accepts` route in its table), a 404, a predicate's refusal, the catch-all and
      capture refusals (the escaped catch-all seed fails its first allocation), the
      query refusals or the coroutine path. Fixed: the table gains an `accepts` group, a
      HEAD route and a `from_text` capture; 25 seeds more. gcov over the seeds:
      negotiate.cpp 13% to 93%, router.hpp 66% to 76%, match.hpp 73% to 81%,
      invoke.hpp 76% to 86%, respond.cpp 65% to 75%.
      - [ ] The fuzz table has no coroutine route: the coroutine path is reached by
            `web_coro_test`, `web_arena_test` and `web_serve_test` only.
    - [ ] WEB-6: `http2`'s `call_handler` is `noexcept` with no handler boundary, so a
      plain table's throw terminates there, though `router.hpp` promises a 500 or an
      aborted stream; a coroutine table given to `http2` drops its `awaited_response`.
      Belongs to http2: `plan/phase-13j-exceptions.md`, the item "HTTP/2's per-stream
      table" under E9.
    - [x] WEB-7: a target or host the `http` client refuses is `fetch_status::
      no_resources`, which the enum documents as "no buffer". Fixed: such a get, and an
      invalid config, is the new `fetch_status::invalid_request`; an empty pool stays
      `no_resources`; `web_fetch_test`.
    - [x] WEB-8: no test kills `find_unquoted`'s quoted-pair skip or
      `host_without_port`'s IP-literal branch (`web_predicates_test`). Fixed: a case
      for each, with their mutations in `tests/mutations.json`.
    - [ ] The benchmark on a quiet machine: the lock refused every attempt (load 8 to
      12), so the README's times are provisional.
    - [ ] The generated dispatcher is not yet equivalent to the hand-written one in
      `web_bench`: 1.25 times its time on both compilers (provisional, load 9), 1.16
      times its instructions, and 1.9 (Clang) to 2.8 (GCC) times its code. The README
      says where it goes: the generic field pass with repeat tracking, split-Accept
      reading, the '%' scan, `Allow` built in the arena (a quarter of the gap), the
      counters, one function per node. Next, in this order (the router self-review):
      `Allow` strings for each trie leaf's method set as constants (about a quarter of
      the instruction gap, and no arena on a 405), a `switch` on field-name length with
      repeats tracked only for Accept, then one `take` per handler signature (the most
      bytes, but it may add an indirect call: measure it last); or give the twin the
      same duties and compare again. Instruction counts by callgrind give ratios a busy
      machine cannot spoil.
    - [ ] A second fuzz table covering Accept negotiation.
    - [ ] A `created` result with a `Location` field (results cover the statuses only).
    - Route tables are types. Dispatch is generated at compile time (constexpr) into
      code equivalent to a hand-written router: a trie over path segments built once as
      a constexpr node array, literals compared by length then bytes, captures parsed
      in place, the method at the leaf. This is the owner's direction (2026-12-13).
    - Routes match on URL and headers (the owner): path, query, Host, Content-Type
      (415), Accept (406) and custom headers. Header names are known at compile time,
      and the fields are read once per request. A router with no header predicates has
      no field loop.
    - Precedence and ambiguity (decided by Claude, 2026-12-13): a literal segment beats
      a capture, as in ASP.NET and hand-written routers. Routes differing only by Accept
      form a negotiated group (RFC 9110 12.5.1). Any other overlap is a compile error
      naming both routes: two captures in one position, a capture type that parses a
      literal neighbour (other than a literal it is beside), or overlapping header
      predicates.
    - A trailing catch-all capture (`{path...}`), which static files need.
    - Binding: application state `T&`, the request's arena, the request, path captures
      (a syntax check in matching, so failure is 404; overflow at conversion is 400),
      and `web::query<"name", T, default>`.
    - The handler boundary (from 13j E8's self-review): http's catch sits in
      `connection::respond`, outside the router, which adds no `try`; its rejections stay
      values, and a throw discards what it set (CORS and `Allow` included). `on_failure`
      lives on the router object (the type given to `serve`), `noexcept`, never
      suspending, and gets the `request_head`, so `web` records the matched route before
      it calls the handler. A coroutine route runs on the streaming path, where a throw
      after the first flush is a reset: `web` buffers small responses until the handler
      returns.
    - Results: text, a status, `web::result<T, Errors...>`, 400/404/405 with `Allow`,
      406, 415 and HEAD. Groups and member-function handlers (controllers). Plain
      handlers may be captureless lambdas given as template arguments.
    - Gates: a `vtr_fuzz` target over matching; a footprint gate (a composition
      without `web` has none of it); a `vtr_benchmark` against a hand-written dispatcher
      for the same routes, on both compilers, on a quiet machine. The probe at load 17
      to 23 measured gcc 10 to 20% slower and code 9 to 26% larger, so close that gap
      or explain it. Compile time at 10, 50 and 200 routes goes in the README (the
      probe took 18.6 s on gcc and 31.4 s on clang at 200: reduce it). A test for
      every rejection, and a compile-failure test for each ambiguity kind.
  - [x] coroutine handlers (M), decision 0102. The buffered-coroutine kind lives in `http`
    (decided by Claude, 2026-12-14): a buffered handler whose call returns an awaitable
    is awaited from one site (`respond_awaited`), reusing the buffered path's body,
    response buffer, forwarding and pipelining; built on the streaming kind in `web` it
    would have duplicated all of that. The router is not a coroutine: with a coroutine
    route it returns a `web::awaited_response` owning the handler's frame, which the
    server awaits, so it adds no frame. `web::handler_task<T>` takes its frame from the
    arena of its `web::arena&` or `const http::request&` parameter (one is required),
    500 when it does not fit; captures and queries by value; `io::cancel_token` binds
    `http::request::stop()`. Evidence: `web_coro_test`, `web_serve_test` (the
    connection's frames equal with a 4 KB and an empty handler on GCC and Clang, the 4 KB
    in the arena; a throw's 500 before the head; a stop; a dropped peer; a fetch through
    the `http` client in the state), `http_awaited_test`, `http_frames_awaited`
    (`libraries/net/http/tests/frames_awaited.json`), `web_footprint_unused` (none of it
    in a plain table), `tests/mutations.json` of both. The awaited kind's frame budgets
    are in their own spec, `frames_awaited.json`, since `frames.py check` reads one
    binary. The spec as given: a buffered-coroutine handler kind in `http`, with its frame
    budget in `libraries/net/http/tests/frames.json`. The router awaits it from one call
    site, and its frames come from the request arena. Under Clang an awaited `vtr::task`
    is elided into its caller, so the handler would live in the connection's frame for
    the connection's life, sized for the largest route; the arena is kept (decided by
    Claude, 2026-12-14, from 13j E7's elision self-review): the handler is a task type
    without the elision attribute (`web::handler_task`), whose promise allocates from
    the request arena, with frame counts tested on both compilers. The router's shape
    for it (the router self-review, 2026-12-14): the matcher stays synchronous; on the
    awaited path the sink binds the parameters first (so a binding failure rewinds the
    arena before any frame exists; `invoke` splits into bind and call), builds the task,
    and the router awaits it from one call site after `match` returns, writing the
    result as the plain path does; the response stays buffered in `http::response`
    until the task completes; a table with no coroutine route instantiates none of it.
    It lands before the example,
    which needs it for its async handler. The handler reaches the composition's I/O
    (the `http` client, a socket factory or a clock) through the application state, so
    the same file runs on every host;
    - [ ] Compile-failure tests for the coroutine handler's rules (no arena parameter, a
      capture or query by reference): they are `static_assert`s, untested; a test like
      `web_refused_*` needs `http`'s include closure.
    - [ ] A coroutine handler's awaited `vtr::task` callees take coro's default pool
      under GCC (elided into the handler's arena frame under Clang); a way to give them
      the request's arena without an allocator argument on each is open.
    - [x] An adversarial review of the coroutine path (part of `web`'s review above:
      WEB-1, WEB-4, WEB-6).
  - [x] the host compositions and `vtr_app` (L). Landed: `platforms/web-host/` (README)
    with `web::run<Api>(state...)` per host, `<vtr/web/app.hpp>`: linux (io_uring,
    `--port`, `/etc/resolv.conf`), uefi (x86_64 and aarch64: entropy, virtio-net, DHCP,
    the console, the resolver following the lease) and sim (twins); `dns::connector`
    (connect by name), `web::basic_fetcher` (the per-fetch upstream) and
    `web::binds_state`; `dns::parse_resolv_conf` (fuzzed); `cmake/vtr-app.cmake`'s
    `vtr_app`; `examples/hello-web` (33 lines) with `hello_web_twin`, `hello_web_qemu`
    (kvm-x86_64 and qemu-aarch64: routes, `/now` 200, 502, 504, the boot time) and
    `hello_web_serve_uefi`; `sim_network.hpp` and the sntp-tool's DNS server moved into
    testing headers. Deviations from the notes below: the fetcher is bound to handlers
    as a state type the host supplies (`web::fetcher&`), not a member of the
    application's state, so the application file names no host type; the resolv.conf
    text is parsed in `dns` (portable, fuzzed) and the file read by the Linux host in
    `platforms/`, not in `hal/`; the twin runs on `sim_network` with static addresses
    (no DHCP), so the run loop of `web_serve_test`/`http_fixture.hpp` was not extracted.
    - [x] hello-web gains a route whose handler throws, answered with a standard
      "500 Internal Server Error" page showing the exception's information (the owner,
      2026-12-14): the demo shows what decision 0096's handler boundary does with a
      failure. Notes:
      - the route throws before the response head (a throw after it aborts the
        connection, and no page can be sent); one `vtr::failure` kind (its kind, code,
        domain and `what()`), and a `std::exception` that is not a `vtr::failure`
        (`what()` only) shown by a second path or a query parameter;
      - the page is a small HTML document with a plain-text fallback by Accept, its
        status line and title "500 Internal Server Error", and the exception's
        information HTML-escaped (a `what()` can hold peer text);
      - an error handler concept (the owner, 2026-12-14): the page is made by a
        customizable error handler, not fixed code. `web` defines the concept (what it is
        given: the request, the caught exception, its stack trace, the response it writes
        into; when it runs: before the head, and what it may not do: throw, await
        unboundedly), a default handler, and how an application supplies its own (a state
        type the table finds, or a host option in decision 0104's shape). The handler
        sees every failure the boundary catches, so a custom one can log, count or render
        JSON instead of HTML; a test supplies a custom handler and checks it ran;
      - a real stack trace (the owner): the default handler prints the exception's stack
        trace, captured at the throw (the throw site's frames, not the catch's), with the
        kind, code, domain, `what()` and the exception's dynamic type. Capture through the
        in-tree unwinder's backtrace (`libraries/core/unwind`, `_Unwind_Backtrace`) in
        the images and the toolchain's on Linux (`std::stacktrace` or `_Unwind_Backtrace`
        from libgcc), at `vtr::raise` or `__cxa_throw`, into a bounded per-exception
        record (no heap; decision 0096's exception slots). Symbolize: function names and
        offsets on Linux (the symbol table, or addr2line-style DWARF); in an image, an
        embedded symbol table (sized and gated) or addresses plus the image's build id
        with a tool that symbolizes them offline (`tools/`) — decide and record which;
      - coroutines in the trace (the owner, 2026-12-14): a handler is a coroutine resumed
        by the executor, so the machine stack at a throw shows the resume path (the
        executor loop, the I/O completion) and not who `co_await`ed whom. The trace shows
        the logical chain too: each awaiting coroutine up to the handler and the server's
        connection task, marked as async frames, beside the machine frames, for every
        throw and with nothing at throw or call sites (the owner, 2026-12-14). Settled by
        probe and research (`research/exception-traces.md`, decision 0107, proposed): every
        vtr promise starts with one async frame header whose link is the continuation it
        already stores (zero bytes, zero instructions); the first coroutine an exception
        leaves attaches the chain to the exception's record (no cost on the success
        path); a build option adds a per-core current frame so throws caught where
        thrown, panics, `std::terminate` and debuggers see the chain too, with each
        `co_await`'s line. Clang's elided frames keep their own header, so the chain is
        the same with and without HALO. The work is phase 13j's T1 to T9; the page's part
        is (b) and (c) below;
      - detail is opt-in and off by default: capturing traces costs every throw and a
        page with internals must not reach every client in a shipped server. Without the
        opt-in the default handler answers a bare 500 and no trace is captured; a
        footprint gate shows a table without it carries none of the page's, the
        capture's or the symbol table's code; the counters (`on_failure`) count the
        failure either way. hello-web opts in;
      - hello.cpp stays one screen (count its lines in the README); the twin and
        `hello_web_qemu` check the status, the page's title, the escaped detail and a
        trace naming the throwing handler's function (symbolized, on QEMU too), and
        that the server keeps serving the next request on the same and on a new
        connection;
      - check `web` and `http`'s handler boundary first: `respond.cpp`, `router.hpp`'s
        promise (500 before the head), http's `on_failure` hook, and the HTTP/2 boundary
        (plan/phase-13j-exceptions.md, HTTP/2's per-stream table; WEB-6), so the page is
        rendered in one place for HTTP/1.1 and later HTTP/2.

      Split in three (the lead, 2026-12-14); decision 0105:
      - [x] (a) the error handler concept and a Linux machine trace. Landed: http's
        buffered and awaited kinds call a handler's `failure_response` (after
        `on_failure`, the response emptied to a 500); `web::error_handler`, found among
        the router's state, and the default `web::basic_error_page<Symbols>` in
        `src/error_page.cpp`, the one place the page is rendered (HTML or text by Accept,
        escaped; kind, code, domain, detail, what(), dynamic type, trace); the new core
        library `throw-trace`, core's `raise` calling its weak `vtr_failure_raised`, a
        ring of 4 records of 16 frames, no heap; `web_host::hosted_symbols` (dladdr,
        demangled; Linux programs linked with exported symbols); each host's
        `web::error_page`; hello.cpp's `/fail` and `/fail/plain` (43 lines). Tests:
        `throw_trace_test`, `web_error_test` (a custom JSON handler among them),
        `http_failure_test`'s failure_response case, `hello_web_twin`, `hello_web_linux`
        (trace naming `fail()`), `hello_web_qemu` (the page, addresses, the next request on
        the same and a new connection); gates `web_footprint_unused` (none of it without a
        handler) and `hello_web_footprint_error_page`.
      - [ ] (b) async frames in the page (decision 0107 items 1 to 3; 13j's T1 and T2):
        `basic_error_page` prints the record's async frames after its machine frames,
        each marked as awaited and named by its `Symbols` (the destroy function's name
        stripped of its clone suffix), and its causes (13j's T6) under "caused by".
        Done when `hello_web_twin` and `hello_web_linux` (GCC and Clang) show `fail()`'s
        coroutine and its awaiters up to the connection task, `hello_web_qemu` the same
        frames as addresses (names are (c)), and `web_error_test` checks the order and
        marking from a handler two awaits deep, elided under Clang; a table without the
        page still links none of it (`web_footprint_unused`). With the full tier on
        (13j's T3) the page also shows each `co_await`'s line on Linux.
      - [ ] (c) names in an image (decision 0107 item 10; 13j's T9): every image carries
        a build id, and `tools/` gains an offline symbolizer that names a page's, a serial
        log's or a panic's addresses from the image's ELF (function and line); hello_web,
        which shows names itself, links the embedded front-coded function table
        (`TRACE_NAMES` in its image), whose size is gated. Done when `hello_web_qemu`'s
        page names `fail()` on kvm-x86_64 and qemu-aarch64, the symbolizer names a
        `coro_exceptions_qemu` panic's frames in its test, and an image without
        `TRACE_NAMES` carries no table (a footprint gate).
      - [x] a throw that bypasses `vtr::raise` (an application's own `throw`) has a trace:
        the capture is the link-time wrap of `__cxa_throw` (below), so every throw is
        recorded, the standard library's too (a hosted program that opts in links
        libstdc++ statically). `find` matches the thrown object's address exactly (the
        allocation wrap forgets a freed one's record); `throw;`, `rethrow_exception` and
        `exception_ptr` copies show the original throw, a `make_exception_ptr` none
        (decision 0105, items 5 and 6). hello-web's `/fail/plain` shows its trace in the
        twin, `hello_web_linux` (named `fail_plain()`) and `hello_web_qemu`.
      - [ ] the streaming kind keeps the bare 500 (no `failure_response`), and HTTP/2's
        per-stream boundary does not call it yet (13j).
      - [x] strict pay-for-use: the hook left `vtr::raise` (decided by Claude,
        2026-12-14: a broken invariant is a defect, not a trade-off). The capture is
        `-Wl,--wrap=__cxa_throw,--wrap=__cxa_allocate_exception` from the INTERFACE
        target `vtr::throw-trace-capture`, linked only into a program that opts in
        (`vtr_app(... TRACES)`), on Linux and in images alike (ld.lld and GNU ld both
        wrap; no LTO): cxxabi is unchanged, no weak test anywhere. `raise` is back at
        86/88 bytes on GCC and 62/64 on Clang, held there on every preset by
        `core_raise_footprint` (each instantiation no larger than a copy of its throw;
        footprint.py's new `--no-larger`); hello_web_https has no wrap
        (`hello_web_footprint_no_trace`) and is 1,066 bytes smaller on linux-gcc, 1,608
        in its kvm-x86_64 image (decision 0105, Evidence).
        - [ ] no Cortex-M or RV32 image links the capture: the wrap under their GCC
          toolchains' linkers, and the walk through `__wrap___cxa_throw` on the EHABI, are
          untried (the UEFI images on x86-64 and AArch64 run it in `hello_web_qemu`).
        - [ ] `throw_trace_bench`'s numbers were taken with the capture at `raise`;
          remeasure on a quiet machine (`measure` skill), with a throw without the capture
          beside it.
      - [x] exported symbols only where the page is: `vtr_app(... TRACES)` (first
        `TRACE_NAMES`), given by hello_web alone (ENABLE_EXPORTS had made every Linux
        app's text 940 KB larger in hello_web_https).
    - [ ] hello-web, the full demo (the owner, 2026-12-14): every HTTP version, time from
      NTP, and JSON in and out, all in the same one-screen `hello.cpp` (count its lines in
      the README; one screen still means at most about 60). Each part opts in with an
      argument to `web::run`, as `web::https` and `web::mdns` do, so `hello_web`'s
      existing footprint gates still say what each part costs, and an application that
      asks for none of it pays nothing. One decision record for the three parts comes
      first: it is a proposal until the owner accepts it. The plan's order stands, and
      hello-web grows incrementally (the owner, 2026-12-14): each part, and each step
      within (c), lands in hello.cpp as soon as what it needs is finished, without waiting
      for the others. In practice (b) and (c)'s h1, TLS and h2 come first; (a) follows
      13i's `pmr` and `json`; h3 follows phase 11. Parts:
      - [ ] (a) JSON in and out. It needs 12d's `json` (the reader and writer above),
        which waits for 13i's `pmr` resource (PLAN.md's order). Then `web`'s JSON
        binding:
        - A type says how it maps to JSON without reflection (C++23 has none), in a
          single declaration beside its members: a constexpr list of names and member
          pointers. The record compares that with aggregate decomposition plus names,
          and with a macro, and picks one.
        - A handler that returns such a type answers 200 with `application/json`,
          written straight into the response's lease with no intermediate document.
        - A handler parameter of such a type is read from the request body.
          `Content-Type` other than JSON is 415. A body that isn't JSON, or doesn't match
          the type (a missing member, a wrong type, an unknown member when the type
          refuses them, a number out of range), is 400 with the path of the first bad
          member. Too large a body is 413. These are values, not exceptions (decision
          0096: input a peer sends).
        - Nested types, arrays (`std::span` out, bounded containers in), optional
          members, strings with escapes and surrogate pairs, and integers and doubles that
          survive a round trip.
        - hello.cpp: `GET /items/{id}` returns an `item` object (`{"id":1,"name":"serve"}`),
          and `POST /items` reads one and answers 201 with it. Its state stays bounded
          (a fixed number of slots; full is 507). The twin tests the round trip and each
          400, 413 and 415.
        - Untrusted input: the binding's fuzz target (`web_json_fuzz`), plus JSONTestSuite
          through `json` (the external-evidence item below).
      - [ ] (b) Time from NTP, not from an upstream HTTP server. The host runs an NTP sync
        loop as a service (`web::ntp("pool.ntp.org")`, the server's name resolved through
        the host's resolver, polled on RFC 5905's schedule with the discipline in
        `libraries/net/ntp`). A handler takes `web::wall_clock&`, which reads the
        disciplined time, or reports "not synchronized" before the first good sample.
        - `/now` answers the time with its offset and the time since the last sync (as
          JSON once (a) lands). Before synchronization it answers 503 with `Retry-After`.
        - It works on every host: the UEFI images and the twin (`sim_network`, a scripted
          NTP server with a set offset) on the native stack, and the Linux process on
          io_uring UDP.
        - Kiss-o'-Death (RATE, DENY), unreachable servers, a falseticker among several
          addresses, and a step against a slew are tested in the twin, with fixed seeds
          and loss.
        - `hello_web_qemu` runs chronyd in the netns lab as the upstream, and checks
          `/now` against it.
        - The upstream-HTTP example it replaces (`web::fetcher`) stays tested in `web`'s
          own tests and the web-app; hello.cpp no longer uses it.
      - [ ] (c) Every HTTP version from one route table: HTTP/1.1 cleartext on 80;
        HTTP/1.1 and HTTP/2 over TLS on 443 (ALPN `http/1.1` and `h2`); HTTP/3 over QUIC
        on UDP 443 (ALPN `h3`).
        - A handler is the same function whichever version carries the request: the
          router's request and response types are version-neutral, and a handler that
          names a version doesn't compile.
        - Discovery: responses on 443/TCP carry `Alt-Svc: h3=":443"; ma=...` (RFC 7838).
          Neither the plain-text upgrade to HTTP/2 nor `Upgrade: h2c` is offered (RFC
          9113 deprecates it). Cleartext 80 serves HTTP/1.1 only, and announces 443 in
          `Alt-Svc` too (RFC 7838 section 2.1).
        - Self-signed certificate: the host makes it at boot. That means a P-256 key from
          the entropy source and an X.509 v3 certificate signed with it, its subject
          alternative names the host name (`vtr.local` with mDNS) and the leased
          addresses. This needs an X.509 DER writer in `x509` (fuzzed through a
          write-then-parse round trip), which doesn't exist yet. The serial console and
          `/cert` print the certificate's SHA-256 fingerprint, so a client can pin it.
          `web::https{}` with no credentials asks for this; given credentials, it uses
          them. The test credentials stay for the web-app.
        - Tests:
          - the twin over every version (with HTTP/3 on the simulated UDP);
          - `hello_web_qemu`: curl `--http1.1`, `--http2` and `--http3-only` (where the
            lab's curl has HTTP/3; otherwise aioquic's client, as `quic_interop` uses),
            each pinning the certificate's fingerprint;
          - a client that follows `Alt-Svc` from h2 to h3 (curl's `--alt-svc` cache).
        - Depends on: the HTTP/2 sub-item of the host's HTTPS above (ALPN h2 on
          `web_host::https_server`); phase 11's HTTP/3 with QPACK, which waits for 11b's
          verdict (the owner's order, 2026-12-13); phase 11's Alt-Svc item. So h1, TLS
          and h2 land first, and h3 follows phase 11.
      - [ ] (d) A color-coded, scrolling event log (the owner, 2026-12-14). It shows on
        the QEMU display at whatever size the host gives, and on the console on Linux.
        Typical events: a DHCP lease, DNS queries and answers, NTP syncs and steps, each
        request (method, path, version, status, duration), TLS handshakes and failures.
        It needs nothing the other parts wait for, so it can land first. A decision
        record first, as part of the record above or its own.
        - [ ] A `log` library (libraries/core/log, standalone, freestanding):
          - A record holds the time, a level, a category (`dhcp`, `dns`, `ntp`, `http`,
            `tls`, the application's own) and a message with typed fields. It is
            formatted by the sink, not at the call site, so a sink that sends structure
            (JSON, syslog's structured data) gets the fields, not a string.
          - A `log::sink` concept, so a sink can be:
            - the console (serial, or stderr on Linux with ANSI colors when it is a
              terminal, honoring `NO_COLOR`);
            - the display;
            - a file (12's `fat`, or a file on Linux);
            - later, remote ones: 12b's syslog, and an Azure Application Insights or
              OpenTelemetry (OTLP/HTTP) exporter, which need `json` and the HTTPS client.
              These are future capabilities of the library, in 12b; hello-web uses none
              of them (the owner, 2026-12-14). The concept only has to admit them.
          - Logging never blocks and never fails the caller. A slow sink (a display, the
            network) drains asynchronously from a bounded per-core ring, counts what it
            drops and says so in the log. Logging is `noexcept` (decision 0096: a log
            failure is not the caller's failure).
          - Pay-for-use: no sink, or a level or category compiled out, costs no code and
            no formatting at the call sites (a footprint gate). Several sinks at once
            (a fan-out) is static composition.
          - The libraries' events go through it, not their own printing: the hosts'
            DHCP, DNS, NTP, HTTP and TLS hooks in `platforms/web-host`, without adding a
            dependency on `log` to `dns`, `http` or `tls` (they report through the hooks
            they have).
          - Tests: the ring's bounds and drops, every sink against a recording fake, the
            ordering across cores, and a fuzz target if it parses anything.
        - [ ] The display sink:
          - On the UEFI hosts: the Graphics Output Protocol's linear framebuffer, kept
            after ExitBootServices, in the mode the firmware chose. That is the QEMU
            window's size: q35's VGA, `xres`/`yres` as given, and `ramfb` or
            virtio-gpu's GOP on AArch64's `virt`. If no GOP exists, the console sink
            alone is used, with no error.
          - A bitmap font made in-tree: generated by a script from a source we own,
            covering ASCII and the box and arrow characters the log uses. The record
            names its size and license origin.
          - A text grid of the framebuffer's columns and rows that scrolls by moving
            pixel rows (or a ring of row offsets), each row colored by level and
            category, with a status line (address, uptime, request count, last NTP sync).
          - A fixed palette that reads in every pixel format GOP offers (RGB, BGR, a
            bit mask).
          - Its library home is decided by the record: the framebuffer access is `hal/`,
            the text grid and font portable.
        - [ ] hello-web logs through it: the console and display sinks on the images,
          the colored console on Linux, and a recording sink in the twin. hello.cpp
          gains at most a line (a sink is the host's choice, an argument to `web::run`
          or the host's default).
        - Tests:
          - unit tests of the grid: scrolling, wrapping, colors and pixel formats,
            checked against images rendered from expected text;
          - `hello_web_qemu` at two display sizes (`-device VGA,xres=...,yres=...` and
            AArch64's `ramfb`): it boots, serves requests, takes a QMP `screendump`, and
            checks the grid's dimensions and that each event's colored line is there,
            matched against the same rendering of the serial log's text;
          - the Linux process's stderr: colored on a terminal, plain otherwise.
      - [ ] (e) IPv6 and mDNS in hello-web itself (the owner, 2026-12-14).
        - IPv6: the UEFI hosts run dual-stack. That means SLAAC with DHCPv6 for the DNS
          server (`dhcp6`), HTTP, HTTPS and HTTP/3 listening on both families, the
          resolver asking AAAA as well as A, and NTP over either family. The Linux host
          listens on both families (11b's IPv6 hosted sockets). The web host README's
          "IPv6: none is wired by a host for a route table" goes away. Tests: the twin on a
          v6-only and a dual-stack `sim_network`, and `hello_web_qemu` with the netns
          lab's router advertisements and dnsmasq's DHCPv6, curl `-6` to the leased
          address.
        - mDNS: `web::mdns("vtr")` in hello.cpp, answering for `vtr.local` with A and AAAA
          records and advertising `_http._tcp` and `_https._tcp`. The self-signed
          certificate names `vtr.local` ((c)).
      - [ ] (f) One example, everything at once (the owner, 2026-12-14). When (c)'s TLS
        and (e)'s mDNS are both in hello.cpp, the separate `hello_web_https`
        (`examples/hello-web/https/`) and `hello_web_mdns` (`examples/hello-web/mdns/`)
        builds are deleted with their sources, and their tests become cases of
        `hello_web_twin` and `hello_web_qemu`. Every part above then lands in that one
        app.
        - Pay-for-use still needs its evidence once the example selects everything. A
          minimal route table (no TLS, mDNS, IPv6, NTP, JSON or log) moves to `web`'s
          tests or `tests/`, not `examples/`. It keeps the footprint gates now on
          `hello_web` (`hello_web_footprint_no_tls`, `hello_web_footprint_no_trace`,
          and the rest) and gains one per new part, so each part's absence is still
          proven. hello_web's own gates change to `--require` for what it selects.
        - The root README's "What is in the image" table is measured again on the full
          image, with the minimal one's size beside it.
    - [ ] The web app rewritten on the router and on the UEFI host (absorbing
      `examples/web-app/uefi.cpp`, its Intel NICs, TLS, mDNS and test services). The split
      (the hello-web self-review, 2026-12-14; about 3.7k lines and 87 CMake tests, images
      and gates), in order:
      - [x] the routes on `web::routes` and `platforms/web-host/uefi` as the UEFI entry,
        with a hook for extra services; web-app's duplicate virtio setup deleted (M,
        first); `examples/web-app/CMakeLists.txt` split per service before the next three
        start, as it is their one shared conflict point. Landed: `app.hpp`'s routes are a
        `web::routes` table (`/`, and `/stats` in the test builds) behind `front`, which
        counts every request, answers 501 for a method no standard defines and passes the
        env's wall clock (`Date`); `<vtr/web_host/uefi.hpp>`: the machine,
        `uefi_host::run_services<S>` (a service set with optional `stack_limits`,
        `address_changed`, `link_changed`, `reports_ready`), `listen_or_panic`, and
        `web::run<Api>` as one set (`route_services`); the virtio-net images
        (`web_app_uefi`, `_test`, `_tls`, `_tls_test`) are `uefi.cpp`'s service set on
        that host (`vtr_app_uefi`); the Intel images keep their bring-up in
        `uefi_intel.cpp`; the CMake in `examples/web-app/cmake/` (`common`, `uefi`,
        `intel`, `tls`, `kernel`, `linux`, `twins`). Tests: `m1_sim_routes` (each method's
        and path's answer, the count), `m1_test.py`'s UEFI checks of one ready line and of
        mDNS probing again after a link flap; `examples/web-app/tests/mutations.json`.
        Behaviour changed against the hand-written handler, no test expectation changed:
        a standard method other than GET or HEAD on a path no route has is 404, not 405;
        refusal bodies are the router's reason phrases ("Not Found"); the UEFI images'
        platform heap is the host's 4 MiB, not 2 MiB; a socket the services cannot bind
        panics instead of returning 1. Image text on kvm-x86_64: `web_app_uefi` 376,787 to
        390,899 bytes (the router, about 9.7 KB of it, as on `web_app_uefi_e1000e`).
        - [x] The router has no 501 for an unrecognized method (RFC 9110 15.6.2: it
          answers 405 where a path matched) and no wall-clock hook: `front` in `app.hpp`
          stands in for both until `web` has them. Closed by the `web` item below.
        - [x] `uefi_intel.cpp` mirrors the host's bring-up (pools, stack, DHCP, the dump)
          for the Intel driver until the next item makes the NIC the host's parameter.
          Landed with the next item: `uefi_intel.cpp` is deleted.
      - [x] the Intel NICs as a template parameter or a probe, with a footprint gate per
        NIC (M). Chosen: a template parameter (one image per NIC at compile time, decision
        0060), since a probe would link every driver into every image and no gate could
        hold. `uefi_host::run_services<S, Nic>` and `start<Nic, Limits>`; a NIC type names
        its `device` and `start(const nic_wiring&)` (`<vtr/web_host/uefi.hpp>`'s
        contract): `virtio_nic` (`virtio_nic.hpp`, `src/virtio_nic.cpp`), `e1000e_nic` and
        `igb_nic` (`intel_nic.hpp`, one template bring-up). The machine is NIC-free
        (`machine`) with the NIC added in `nic_machine<Nic>`; the run loop and link watch
        are templates in the header, so `src/host.cpp` names no driver; the route table's
        service set and fetcher moved to `uefi_routes.hpp` so `host.cpp` needs no NIC
        header; `vtr_app_uefi` takes `NIC virtio|e1000e|igb` and links that driver only.
        `uefi.cpp` picks the NIC from `VTR_WEB_APP_NIC_E1000E`/`_IGB` (virtio-net
        otherwise) and reports its counters; the Intel images are its service set
        (`intel.cmake`). Gates: `m1_footprint_uefi_e1000e`, `_igb` now also require
        `uefi_host::`, and new `m1_footprint_uefi_e1000e_test`, `_igb_test` forbid
        virtio-net, the other chip and the segmentation pool; `m1_footprint_uefi_test`
        requires that pool and forbids `vtr::e1000::`. Tests unchanged: `m1_uefi_e1000e`,
        `m1_uefi_igb` (`_shipped`). Behaviour changed for the Intel images, no expectation
        changed: the host's 4 MiB heap (was 2 MiB), and a socket the services cannot bind
        panics instead of returning 1. `.text` on kvm-x86_64 (`footprint.py report`, the
        same tree before and after): `web_app_uefi` 315,750
        to 314,998 bytes; `web_app_uefi_e1000e` 304,918 to 307,014; `web_app_uefi_igb`
        305,446 to 307,542 (the host's console DHCP host and hooks).
        - [ ] `web::run<Api>` (a route-table application) builds on virtio-net only: it has
          no way to name an Intel NIC, nor does `vtr_app`. The design (the Intel NICs
          self-review, 2026-12-14; S): the build chooses, not the application file;
          `vtr_app(NAME SOURCES NIC e1000e)` passes `NIC` to `vtr_app_uefi`, which adds an
          include directory holding `vtr/web_host/board_nic.hpp` for that NIC (`using
          board_nic = uefi_host::e1000e_nic;`); `web::run` calls
          `run_services<route_services<...>, uefi_host::board_nic>`; an Intel
          `hello_web` image with a footprint gate. Choosing a type by include path is
          allowed when the header is per build (no shared constant changes); say so in
          `.claude/rules/compositions.md`.
        - [ ] The size lines in this item use two measures: the first sub-item's is
          `llvm-size`'s Berkeley text (`.text`, `.rodata`, `.eh_frame`), the Intel
          sub-item's `.text` from `footprint.py report`; a size claim names its measure.
      - [x] TLS (M to L): how an application asks for HTTPS (a config field or a second
        route table), proposed in a decision record by the worker. Chosen (decision 0103,
        proposed): an argument of its own type, `web::run<Api>(web::https{.credentials =
        web::tls_credentials(chain, key)}, state...)`, declared with each host's overload
        by `<vtr/web/https.hpp>`; one table and one router on the HTTP port and on
        `https::port` (the Linux host's `--https-port`), one budget; credentials with no
        default, the DRBG from the host's entropy. The server (accept loops, budget, TLS
        slots, deadline, counters) moved from `examples/web-app/https.hpp` to
        `platforms/web-host/common` (`web_host::https_server`, `limits.hpp`); the Linux
        file credentials to `linux/include/vtr/web_host/linux_tls.hpp`; the image's DRBG
        and clock to `uefi_https.hpp` (`https_server_for`, `https_route_services`); web-app
        keeps its credentials and aliases. `hello_web_https` (hello.cpp unchanged, its
        `app_main` renamed by include) on every host. Tests: `hello_web_https_twin`,
        `hello_web_https_qemu`, `hello_web_linux` and `hello_web_https_linux` (the Linux
        host's first ctests), `hello_web_footprint_no_tls` (`hello_web` has no TLS) and
        `hello_web_https_footprint`; web-app's TLS tests unchanged and passing
        (`m1_uefi_https*`, `m1_sim_https*`, `m1_linux_*_https*`, `m1_tls_*`). `.text`
        (`footprint.py report`, kvm-x86_64, the same tree before and after):
        `web_app_uefi` and `hello_web` unchanged (314,998 and 293,862);
        `web_app_uefi_tls` 578,047 to 577,839, `_tls_test` 588,607 to 588,383;
        `hello_web_https` 559,078. Mutations: `examples/hello-web/tests/mutations.json`,
        `examples/web-app/tests/mutations.json`.
        - [ ] HTTP/2 (ALPN h2) on the host's HTTPS: `examples/https` keeps its own server
          for it; `web_host::https_server` offers no ALPN.
        - [ ] A route table's credentials from files on the Linux host (`--tls-chain`,
          `--tls-key` for `web::run`): the application gives them today.
        - [ ] `examples/https/https_app.hpp` still mirrors `converted_of` and its own TLS
          slots rather than using `web_host::https_server`.
        - [ ] `signer_or_panic`'s refusal of a key that is not the leaf's has no test (a
          panic at construction; the spec keeps it as surviving).
      - [x] mDNS and the discard, chargen and bulk services as optional host services with
        pay-for-use gates (S to M). What it needs from the host (the HTTPS-on-host
        self-review, 2026-12-14): `run` takes any set of options in any order, each
        recognised by its type (a `web::host_option` concept, so one constrained plain
        `run` per host excludes every option); the stack limits summed from the selected
        options at compile time (today a fixed 48 TCP connections, so mDNS's socket could
        fail to bind and panic); the test services on the shared connection budget or a
        reserve of their own; an `mdns` option taking the host name, with the host checking
        under `https` that the certificate covers `<name>.local`; a footprint gate per
        option, shaped like `hello_web_footprint_no_tls`. Landed (decision 0104, amending
        0103 item 1): `web::host_option` and `web_host::split_options`, one `run` per host;
        `web::mdns("vtr")`, `web::test_services{}` and `web::https` each with a part per
        host (`host_*.hpp`), the UEFI and sim parts on `native_mdns` and
        `native_test_services` in `common` (the bulk services moved there); the UEFI set
        `option_services<App, Nic, Options...>` sums each option's `needs` into the stack
        limits; the test services take a reserve of their own (`2 * bulk_sessions + 2`
        connections, two listeners); `require_leaf_covers` under `mdns` and `https`.
        web-app's UEFI images run on the set (`uefi.cpp` keeps its routes, counters, dump
        and NIC counters); `hello_web_mdns` (hello.cpp plus `web::mdns("vtr")`) with its
        twin and QEMU test; gates `hello_web_footprint_no_{tls,mdns,test_services}` and
        `hello_web_mdns_footprint`. `.text` (kvm-x86_64, `footprint.py report`), before
        and after: web_app_uefi 314,998 / 313,910; web_app_uefi_test 335,318 / 334,854;
        web_app_uefi_tls 577,839 / 577,745; web_app_uefi_tls_test 588,383 / 588,833;
        web_app_uefi_e1000e 307,014 / 305,910; web_app_uefi_e1000e_test 326,998 /
        326,438; hello_web 293,862 / 293,574; hello_web_https 559,078 / 558,934;
        hello_web_mdns (new) 348,118.
        - [ ] The Linux host has no mDNS or test-services part (its headers refuse them);
          `hello_web_mdns` builds for UEFI and the twin only. Size S (about 120 to 160
          lines, from `examples/web-app/linux_sockets.cpp`); uring needs nothing new
          (`udp_options`' multicast fields, `interface_address`); the host needs
          `--interface` and `--hostname`, an address poll (no lease event on Linux), port
          5353 shared with avahi, a refusal message (not a panic) for the privileged ports
          9 and 19, and a ready line; decide whether `web::mdns` takes a runtime interface.
        - [ ] web-app's UEFI handler is still its own `front` around the router (the
          request count) with `/stats` over its counters, not a plain `web::run` route
          table. What remains (each S to M): a router-level request count the greeting
          reads; `/stats` over the host's counters (a host-provided state, or a route
          binding the service set); the 30 s counter dump and `lingering_rejections` as a
          host option or setting; the NIC choice in `web::run` (the `board_nic` item).
        - [ ] web-app's Linux, TAP, GEM and Pi compositions keep app.hpp's own mDNS and
          bulk services rather than host options.
        - [ ] `require_leaf_covers`' panic (a leaf that does not cover `<label>.local`) has
          no test: a panic at start; the covered case and `leaf_covers` are tested.
        - [ ] No QEMU test sees the summed limits: the stack's defaults already hold every
          image's options at the tests' load (the call site's mutation survives, kept in
          `examples/web-app/tests/mutations.json`); `with_needs` and `needs_of` are proven
          by `hello_web_mdns_twin`. The fix (the host-options self-review): 
          `option_services` takes its base limits from `App` (the stack's defaults when
          absent), and web-app's test image sets them tight, so a missing sum fails to bind
          ports 9 and 19 and panics at boot, which `m1_uefi` sees; the survives entry goes.
        - [ ] The simulated stack asserts no socket or listener is open when it is destroyed
          (the twins segfaulted when the environment outlived the stack); then a rule in
          `.claude/rules/compositions.md` beside it.
      - [ ] HTTP/2 on the host's HTTPS as an opt-in `.h2` field of `web::https` (an empty
        tag by default), after checking `http2::serve_connection` can dispatch to a route
        table; it retires `examples/https`'s copy of the TLS slots (M; its `.text` was
        never measured, its bss about 3.5 MiB at 24 slots);
      - [x] `libraries/net/web`'s `fetch.hpp` names four parameters `arena`, which shadows
        `bind.hpp`'s `web::arena` under GCC's `-Wshadow` when `bind.hpp` comes first: rename
        them `into`, with a linux-gcc translation unit including both in that order
        (`web_fetch_test.cpp` includes bind.hpp, then fetch.hpp);
      - [ ] the GEM, Raspberry Pi and kernel boards, later, as add-board work per board.
    - [ ] A ctest for the Linux host: `hello_web_linux` and `hello_web_https_linux` (the
      routes over HTTP and HTTPS in a network namespace, SIGTERM's exit) landed with the
      TLS item; `/now` through a resolver is not tested on Linux.
    - [ ] The UEFI host's `lease_resolver` before a lease (`no_servers` at once) has no
      test; `hello_web_qemu` exercises it after the lease only.
    - [ ] A footprint gate for hello-web: no resolver, connector or client in an
      application whose table takes no fetcher.
    - [ ] Whether `alloc::arena_ref` is a `frame_allocator_source` (the client's frames
      from the request's arena under GCC): not checked.
    - [x] The Linux host sends no `Date` field (the router has no wall clock hook).
      Closed by the wall clock below.
    - [x] From the web-app router self-review (2026-12-14), one `web` item (S to M).
      Decision 0101 item 10 (an amendment, proposed). Image text on kvm-x86_64 (Clang 20
      `-O2`), main at 5e6ea301 against this item: `web_app_uefi` 389,863 to 388,707
      bytes, `web_app_uefi_e1000e` 381,659 to 380,487, `hello_web` 368,815 to 366,395;
      `web_app_uefi_tls` 704,548 to 704,872 (+324: it drops `uri::parse` too, but
      its HTTP and HTTPS connections each instantiate the router's new answers and inline
      differently; not attributed symbol by symbol). The router's dispatch grew from
      479 to 725 bytes for the 501 and `OPTIONS *`.
      - [x] `OPTIONS *` answers 200 with `Allow` listing the table's methods and an
        empty body, with a counter; `*` with any other method stays 400 (today the
        router's `split_other` answers 400, against RFC 9110 9.3.7); a `web_test` case,
        a fuzz seed and a mutation. Landed: `router_stats::server_options`; `web_test`,
        `web_serve_test` (Content-Length: 0 on the wire), `m1_sim_routes`; seed
        `options_asterisk`; `web_match_fuzz` checks the answer.
      - [x] a method no standard defines answers 501 (a nine-entry table of standard
        methods; a method the table routes wins), with `router_stats::not_implemented`.
        Landed: `detail::standard_method` (`src/respond.cpp`), checked before the
        target, so "BREW *" is 501; seed `not_implemented`.
      - [x] the wall clock: a `State` with `std::int64_t unix_time() const` gives the
        router a `unix_time()` member so `http` sends `Date` (a table without one pays
        nothing); the Linux host binds its realtime clock, closing the gap above;
        web-app's `front` then shrinks to its request count. Landed: `web::wall_clock`,
        the first such state wins; `linux_host::realtime_clock` passed last by the Linux
        host's `run_with`, so the plain and the HTTPS server both send Date
        (`hello_web_linux` and `hello_web_https_linux` check it on every response);
        web-app's env clock is the router's state `env_clock`, and `front` keeps the count
        and forwards `unix_time`.
        - [ ] That a table without a clock has no `unix_time()` is a compile-time
          property (`static_assert`s in `web_test`); no mutation of the `requires` clause
          builds, so it has no mutation entry.
      - [x] a light absolute-form splitter in `uri` for the router's `split_other`, with
        a footprint gate forbidding `uri::parse_authority` (about 5.9 KB of the router's
        9.7 KB per image is `uri`'s full parse). Landed: `uri::split_absolute_target`
        (`origin_parts`), taking exactly what `parse_target` takes (no leniency on
        input: an IP literal is checked against the IPv6 or IPvFuture grammar), tested
        against it in `uri_test` and by an exact differential in `uri_fuzz`;
        `m1_footprint_uefi` forbids `uri::parse_authority` and `uri::parse(` and requires
        the splitter. `uri::is_ipv6` is now one pass (1,069 bytes where `is_ipv6` and
        `ipv6_groups` were 1,693), checked in `uri_fuzz` against the two-sided form; a
        2-minute `uri_fuzz` run (1.2 million inputs) was clean. `valid_chars` is out of
        line (208 bytes less in the image). uri's code in `web_app_uefi`: 5,938 bytes
        before, 3,072 after (the splitter 1,656, `is_ipv6` 1,069, the character table
        256, `valid_chars` 91); the exact IP-literal check costs about 1.2 KB over a
        characters-only check.
    - [ ] `m1_uefi_idle` under a minute (67 s; two 30 s counter dumps): a 20 s
      `dump_period` in one place, `check_idle` taking its window from two dumps'
      `vtr.uptime_ms` (about 45 s, the claim unchanged); the GEM image's PHY-poll bound
      follows the same period.
    - [ ] `m1_sim_week` under a minute (68 s on linux-gcc): shrink or split it (the web
      router fixes' self-review, 2026-12-14).
    - [ ] `uri`: `parse_target` built on `split_absolute_target` plus a host parse, so the
      grammar has one implementation (today the fuzz differential holds the two equal);
      when `uri` next changes.
    - [ ] `router::unix_time()` takes the first state that is a `wall_clock` silently: a
      `static_assert` that at most one is, replacing the "first clock wins" test.
    - a linux-host composition on io_uring;
    - a host header for x86_64-uefi and aarch64-uefi that wires entropy, the NIC, DHCP,
      the DNS resolver (from the lease's DNS server) and the console, absorbing the setup
      the web app's UEFI file writes by hand;
    - an `http` client that connects by name: it resolves through the host's resolver,
      tries the addresses it gets in turn, and reports a resolution failure distinctly
      from a connection failure. Check first whether the client already has this;
      `examples/sntp-tool` shows the resolver composed by hand;
    - the Linux host's DNS server comes from the system's resolver configuration, not
      from DHCP: the text is parsed in `dns` (portable, fuzzed), and only the file is
      read in `platforms/` (it names an OS file);
    - a simulated host running the same application file in ctest, with fixed seeds and
      link faults;
    - a `vtr_app(NAME SOURCES DEPS)` CMake function;
    - the example in examples/hello-web with a QEMU test that sends a request and
      records the boot time. The web app is then rewritten on the router, as a check
      that nothing is lost;
    - from the coroutine handlers' self-review (2026-12-14): `http::client` takes a
      connected stream, serves one request at a time and is spent after a failure, so
      the application state holds a per-fetch upstream (`fetch(path, arena, stop)`:
      resolve, connect, a fresh client each time), built on a small generic
      connect-by-name type over (resolver, stream source, timers) that reports
      name-not-found, resolver timeout, connect failure and response failure as
      distinct values; the 502/504 mapping is the application handler's, on its one
      screen; the host picks only the resolver's server and the sockets; the handler
      passes its `io::cancel_token` (without it, shutdown waits out the client's 30 s
      head timeout). On UEFI the resolver reads the lease's DNS server at each lookup and
      answers with an outcome before the first lease. Arenas are sized for the largest
      handler frame measured on Clang, where the client's coroutines are elided into the
      handler's arena frame (16 KB in `web_serve_test`; the default `handler_room` is
      too small), with `router_stats::no_room == 0` asserted; the client gets its own
      buffer pool. The twin's DNS server answers from the DHCP-given address (or the
      resolver drops it) and is tested with NXDOMAIN, no answer and a truncated answer.
      Before the twin copies them a third time, the simulated run loop and stream
      exchange (`web_serve_test`, `http_fixture.hpp`) and the sntp-tool's DNS server move
      into testing headers. Check whether `alloc::arena_ref` is a
      `frame_allocator_source`: it decides whether the client's frames come from the
      request arena under GCC;
  - [x] a run command, tools/run.py, and a serve mode in `qemu_run.py` that boots an image
    with a host port forwarded and no timeout (S; independent, may land first).
    `tools/run.py APP --host linux|uefi-x86_64|uefi-aarch64 --port N` builds the target,
    then runs the Linux process or `qemu_run.py --serve --forward N:80` (QEMU's
    user-mode network; the native DHCP client takes 10.0.2.15 from slirp's server), prints
    the URL, stops on Ctrl-C. Applications are entries of `tools/run_apps.json`.
    Evidence: `tools/tests/test_run.py`, `run_serve_uefi` (boots, GET /, Ctrl-C, a killed
    runner takes its guest), `tools/tests/run_mutations.json`.
    - [ ] `--host uefi-aarch64` is not booted by a test (its command line is unit-tested):
      add `run_serve_uefi` to the `qemu-aarch64` preset once a TCG boot fits its minute.
    - [x] The hello-web example's entry in `tools/run_apps.json` (linux, uefi-x86_64,
      uefi-aarch64); `run_serve.py` takes `--app` and `--expect`, and
      `hello_web_serve_uefi` runs it on hello-web.
  - JSON binding (M), after `json`: field descriptions, a `web::json<T>` parameter (415,
    400, 413, 422), and JSON results;
  - filters on routes and groups, as a compile-time chain (S to M);
  - an OpenAPI document generated at compile time from the route types (M, optional);
  - static files on `fat`, with conditional (RFC 9110 13) and range (RFC 9110 14)
    requests. These are the first application that uses storage. Each is a catch-all
    route;
  - server-sent events;
  - multipart form data (RFC 7578);
  - in the client, redirects and cookies (RFC 6265);
  - HTTP caching (RFC 9111), last.
- [ ] External test evidence (`plan/rules.md`, GAP-35 to GAP-37): JSONTestSuite for
      `json`; the Canterbury and Silesia corpora for `compress`; a headless-browser
      harness, which GAP-4's discovery and the Bluetooth page need.
