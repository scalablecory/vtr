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
  - URI parsing and normalization as a public API (RFC 3986), fuzzed. Routing uses it,
    never its own decoder (S to M);
  - the per-request arena's gaps, before the routing core (S to M; from the arenas
    self-review, 2026-12-13):
    - room for handler allocations: `default_arenas` is the head and trailer budgets
      plus 64 bytes, so a large head leaves a handler almost nothing. A `handler_room`
      setting;
    - typed allocation (`make<T>()`, `copy(string_view)`) in place of casts from
      `void*`;
    - a stable `web::arena` object a handler binds by reference (`arena_ref` is a
      value);
    - mark and rewind, so a rejected route's decoding is not kept;
    - a streaming handler's `take_arena()`, effective at the body's end, with the
      trailers parsed into the taken arena;
    - the failing-at-the-k-th-allocation test source, written twice today (http and
      http2 tests), moved to `vtr/allocators/testing/` before `web` becomes the third
      user;
  - the routing core (L), after 13h's caller-specified arenas:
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
  - coroutine handlers (M): a buffered-coroutine handler kind in `http`, with its frame
    budget in `libraries/net/http/tests/frames.json`. The router awaits it from one call
    site, and its frames come from the request arena. Under Clang an awaited `vtr::task`
    is elided into its caller, so the handler would live in the connection's frame for
    the connection's life, sized for the largest route; the arena is kept (decided by
    Claude, 2026-12-14, from 13j E7's elision self-review): the handler is a task type
    without the elision attribute (`web::handler_task`), whose promise allocates from
    the request arena, with frame counts tested on both compilers. It lands before the example,
    which needs it for its async handler. The handler reaches the composition's I/O
    (the `http` client, a socket factory or a clock) through the application state, so
    the same file runs on every host;
  - the host compositions and `vtr_app` (L):
    - a linux-host composition on io_uring;
    - a host header for x86_64-uefi and aarch64-uefi that wires entropy, the NIC, DHCP,
      the DNS resolver (from the lease's DNS server) and the console, absorbing the setup
      the web app's UEFI file writes by hand;
    - an `http` client that connects by name: it resolves through the host's resolver,
      tries the addresses it gets in turn, and reports a resolution failure distinctly
      from a connection failure. Check first whether the client already has this;
      `examples/sntp-tool` shows the resolver composed by hand;
    - the Linux host's DNS server comes from the system's resolver configuration, parsed
      in `hal/` (it names an OS file), not from DHCP;
    - a simulated host running the same application file in ctest, with fixed seeds and
      link faults;
    - a `vtr_app(NAME SOURCES DEPS)` CMake function;
    - the example in examples/hello-web with a QEMU test that sends a request and
      records the boot time. The web app is then rewritten on the router, as a check
      that nothing is lost;
  - a run command, tools/run.py, and a serve mode in `qemu_run.py` that boots an image
    with a host port forwarded and no timeout (S; independent, may land first);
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
