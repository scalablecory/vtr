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
- [x] `json`: a streaming reader and writer that don't allocate (RFC 8259), useful
      without HTTP, benchmarked (GAP-10). `libraries/formats/json`, decision 0109.
  - [x] An adversarial review of `json` in a fresh session (the `adversarial-review`
        skill): `plan/reviews/2026-12-15-json.md`, repros in its `.patch`, mutants in its
        `-mutations.json`.
    - [x] JSR-1: a 5-byte double (`8e307`) takes about 25 µs to read, about 4 µs a byte;
          a 64 KiB body of them 270 ms, five times the README's "about 50 ms": correct
          "Known hazards" and the faster-exact-path item's numbers, add the benchmark case.
    - [x] JSR-2: `writer::value` takes a `char`, `char8_t` or `wchar_t` through
          `value(double)` and writes its code (`[97,98,99]`): delete the overload for
          character types, before 12g (a)'s binding maps a `char` member.
    - [x] JSR-3: before the first `next()` the reader says `token::error` and
          `unexpected_end` for a valid text, and `offset()` subtracts from a null pointer.
    - [x] JSR-4: four wrong comments and README lines (the review's table), the
          `track_path` cost per level among them.
    - [x] JSR-5: seven surviving mutants (the decimal's `truncated` flags, the exponent's
          saturation, escapes and UTF-8 cut off by the end of the text, `buffer_sink`'s
          exact bound): apply the patch's cases and move the review's spec entries into
          `tests/mutations.json`.
    - [x] JSR-6: a dead store of `need_comma_` in `key()`.
    - [x] JSR-7: `json_read_fuzz` never calls `skip()`.
  - [ ] JSONTestSuite's files run as they are, from a checkout outside the tree, with
        the results compared with `json_conformance_test`'s cases (the tests here are
        written from the files' names).
- [ ] `charconv` (the owner, 2026-12-15): number to and from text as one generic,
      freestanding library, libraries/core/charconv (`vtr::charconv`), so no component
      writes its own. The hosted `std::to_chars`/`std::from_chars` for floating point are
      not in an image, which is why `json` carries its own.
  - [x] The move, after the JSR fixes land: `json`'s `to_integer`, `to_double`,
        `format_double` and the big decimal (`detail/decimal.hpp`, `src/to_double.cpp`,
        `src/format_double.cpp`) with their tests, fuzz target, benchmark cases, mutation
        entries and the open speed item below, as a pure move in its own commit. `json`
        keeps only its number grammar (no leading zeros, no `+`, no `inf`, `nan` or hex)
        and calls `charconv` for the value.
  - [ ] A double near the ends of the range or subnormal takes up to 4.4 µs to read
        (about 0.9 µs a byte, "8e294") and 21 to 31 µs to write (`charconv`'s README,
        "Known hazards"): a faster path (Eisel-Lemire before the decimal, Ryu-style
        shortest digits) if a peer's body of such numbers matters.
  - [x] The API: integers of every width to and from decimal text (range errors as
        values); text to double, correctly rounded; double to its shortest round-trip
        text; double to fixed precision (a given number of fraction digits, correctly
        rounded) for the log and status pages. Each in its own object file, so an
        integer-only program links no floating-point code (a footprint gate checks it).
  - [x] Its README, benchmark against `std::to_chars`/`std::from_chars` (hosted), the
        `new-library` gates.
    - [x] The benchmark's absolute numbers on a quiet machine: retaken under the lock at
          load 0.97 to 1.00 (2026-12-16), in the README.
      - [ ] `format_integer<int64_t>` reads 21.3 ns (200 instructions, `insn.py`)
            where the loaded run of 2026-12-15 gave 7.5 ns, now twice `to_chars`'s
            9.8 ns: find which change slowed it, or whether the first figure was wrong.
  - [x] An adversarial review of `charconv` in a fresh session
        (`plan/reviews/2026-12-15-charconv.md`: no wrong value against an exact-rational
        reference; the findings below, with the repro patch and mutation spec beside it).
    - [x] CCV-1: `format_double`'s interval ends had no case (an even significand's
          inclusive lower end, an odd one's exclusive upper end: two mutants survive
          `charconv_test`); land the report's case with eighteen doubles whose interval
          ends on a short decimal ("7e+22"), and the review spec's entries in
          `tests/mutations.json`. Done 2026-12-15: the case, and all twelve review
          entries (seven killed, five expected survivors) in the spec.
      - [ ] Rerun `charconv_test`'s 29 older mutation entries (their oracle gained a
            case; about 70 minutes, in the background to a file).
    - [x] CCV-2: the double tests' verdicts are glibc's `strtod`/`snprintf` and
          libstdc++'s `std::to_chars`, not a higher-precision reference: land the
          report's exact-rational oracle (`exact_oracle.py` with its probe, 11.5 s) as a
          ctest test. Done 2026-12-15: `charconv_exact_oracle` (about 10 s on
          linux-gcc), on the shared `tools/reference/exact_double.py`; the glibc and
          libstdc++ checks stay as cross-checks.
    - [x] CCV-3: the README's stack figures (0.9 and 2.5 KiB) are under the measured
          frames (`format_double` 2,720 bytes alone at `-O2`, callees extra): state
          measured figures, callees and debug builds included. Done 2026-12-15: every
          frame summed per entry point at four presets' flags (`format_double` up to
          3,016 bytes, linux-gcc `-Og`).
      - [ ] libgcc's soft-float and division frames on RV32 and Cortex-M are not in the
            figures (no per-function stack tool: plan/tools.md's `stack_usage.py`).
    - [x] CCV-4: the README's "about 8 µs" for a text read twice is 28 to 34 µs at the
          ends of the range (805 bytes): correct the hazard's figure. Done 2026-12-15:
          the review's figures, labelled as a probe off the lock at load 4.06;
          `charconv_bench` gained the three 805-byte "read twice" cases.
      - [x] Those cases' numbers under the measurement lock on a quiet machine: 28.0
            and 28.4 µs for the 805-byte ties, 13.0 µs for the 804-byte one (load 0.97
            to 1.00, 2026-12-16), in the README's table and hazard.
    - [x] CCV-5: no test runs the double conversions on a no-OS target (libgcc's 64-bit
          division and soft-float doubles on `qemu-riscv32` and `qemu-cortex-m`): a QEMU
          run of fixed cases. Done 2026-12-15: `charconv_values_qemu`
          (`tests/freestanding/charconv_values.cpp`, cases from exact rationals at build
          time), passing on the five no-OS presets; three mutation entries run on
          qemu-riscv32 and qemu-cortex-m.
    - [x] CCV-6: the fuzz target's oracle (`double_grammar`, `integer_grammar`, the
          expectations) is in `fuzz/charconv_fuzz.cpp`, not in a `fuzz/` header a test
          unit-tests. Done 2026-12-15: `fuzz/charconv_fuzz_grammar.hpp`,
          `charconv_fuzz_check_test`, eight mutation entries.
  - [x] One shared test helper for the forked panic check, `panics()`, now copied
        between `json`'s `tests/json_writer_test.cpp` and `charconv`'s
        `tests/charconv_format_test.cpp` (each marked "mirrored in"). Done 2026-12-15:
        `vtr/testing/panics.hpp` in `tools/testing`.
    - [ ] Other tests fork and check SIGABRT by hand (`core_cache_test`,
          `steering_test`, and others found with `git grep "SIGABRT"`): not converted.
  - [x] Tests the json fixes left (self-review 2026-12-15): one that fails when
        `to_double`'s `half_window` margin is too small (texts whose dropped digits sit
        just inside it), and a unit test of `json_read_fuzz`'s skip checker.
  - [ ] The callers moved onto it, one component per commit, each under its own tests
        and footprint gates, with `footprint.py diff --symbols` on the images that link it:
    - [x] `log`'s `write_real` first: it scales by repeated division (inexact, and up to
          about 300 iterations for a large value); it becomes the shortest or fixed form.
    - [ ] The hand-written integer conversions (`'0' +`, `- '0'`, `% 10` loops): found
          with `git grep` for those patterns; each kept only where a protocol's grammar
          needs it (fixed-width fields), with the reason in a comment.
      - [x] `web`: `time_page`'s integers, the fetcher's Host port, `bind`'s
            `parse_integer`.
      - [x] `http`: the parser's Content-Length and Host port (`parse_decimal`), the
            clients' request Content-Length (`detail/request_head.hpp`).
      - [x] `http`'s server head (`detail/server_response.hpp`'s `put_num`,
            `server.hpp`'s length digits) and the fixed-width fields (`parser.hpp`'s
            date digits, `prepared.hpp`'s status, the parser's version and status
            digits: a comment each).
      - [x] `http2` (its server too), `mdns` (the rename suffix in
            `detail/responder_impl.hpp`), `x509` (DER time), `fat` (`name.hpp`'s
            `with_tail`), `nmea`, `hatproto` (`text.hpp`'s `uint`), `stability`
            (`telemetry.hpp`), `log`'s `write_unsigned`, web-host's event log, and the
            UEFI and aarch64 demos and entries. Fixed-width fields stayed in place with a
            comment each (DER time, the event log's RFC 3339 time, `:status`, the demos'
            digits); the Linux hosts' `parse_port` moved too.
      - [ ] `web`'s status page writes its fixed decimals (`writer::fixed`, half away
            from zero from a scaled double) with `charconv::format_fixed`.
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
  - [x] URI parsing and normalization as a public API (RFC 3986), fuzzed. (done: plan/done/phase-12d-application-libraries.md)
    - [ ] A compliance matrix for RFC 3986 (`research/protocols/standards.md` says "no
      matrix yet").
    - [ ] `http`'s own request-target checks (`check_target` and `valid_host` in
      `libraries/net/http/src/parser.cpp`) duplicate `uri::parse_target`; switching
      them adds an `http` to `uri` dependency and moves a hot path, so it waits for a
      measured comparison (the URI self-review, 2026-12-14): `http_bench`'s request parse
      and `benchmarks/compare/http-parser` with each, quiet machine, both compilers;
      switch if within about 2%, every target refused today still refused over the
      `http_parser_fuzz` corpus, `http_footprint` growing by no more than uri's size,
      and the dependency recorded in `rules.json` and `libraries/net/README.md`.
    - [x] An adversarial review of `uri`... (done: plan/done/phase-12d-application-libraries.md)
    - [x] URI-1 (review 2026-12-14-uri)... (done: plan/done/phase-12d-application-libraries.md)
    - [x] URI-2: a one-segment text... (done: plan/done/phase-12d-application-libraries.md)
    - [x] URI-3: decoded control bytes... (done: plan/done/phase-12d-application-libraries.md)
    - [x] URI-4: a literal matches an... (done: plan/done/phase-12d-application-libraries.md)
    - [x] URI-5: `parse_target` refuses... (done: plan/done/phase-12d-application-libraries.md)
    - [x] URI-6: `request_target::size`... (done: plan/done/phase-12d-application-libraries.md)
    - [x] URI-7: `uri_test` checks `decodes_to("%zz", "\xff")`... (done: plan/done/phase-12d-application-libraries.md)
    - [x] URI-8: eleven seeds (every target form, rootless dot rules, https's default... (done: plan/done/phase-12d-application-libraries.md)
      - [ ] A gcov replay to confirm the listed lines are now reached (not rerun) and a
        `ci.sh fuzz` run of `uri_fuzz` with the new properties.
    - [x] URI-9: `router.hpp`'s header... (done: plan/done/phase-12d-application-libraries.md)
  - [x] the per-request arena's gaps... (done: plan/done/phase-12d-application-libraries.md)
  - [x] the routing core (L), after 13h's caller-specified arenas. (done: plan/done/phase-12d-application-libraries.md)
    - [ ] A request whose Content-Type some route at its path accepts, but whose Accept
      rules out every such route, answers 415 when a later route of another Content-Type
      refused first (`match.hpp`'s `choose` keeps the first refusal): it should be 406,
      the more specific refusal. `web_accept_fuzz`'s reference copies today's answer
      (`fuzz/accept_fuzz.cpp`, seed `up_refused_type`) and changes with the fix.
    - [x] An adversarial review of `web`... (done: plan/done/phase-12d-application-libraries.md)
    - [x] WEB-1 (review 2026-12-14-web)... (done: plan/done/phase-12d-application-libraries.md)
    - [x] WEB-2: a catch-all binds a... (done: plan/done/phase-12d-application-libraries.md)
    - [x] WEB-3: `basic_fetcher` reports... (done: plan/done/phase-12d-application-libraries.md)
    - [x] WEB-4: a peer that drops does not stop the coroutine handler it started; each... (done: plan/done/phase-12d-application-libraries.md)
      - [ ] A request with a body is not watched (a failed read gives the buffer that
            holds the body back to its pool); its handler still runs to its own end.
    - [x] WEB-5: `web_match_fuzz`'s seeds never reach `negotiate.cpp`'s Accept parser... (done: plan/done/phase-12d-application-libraries.md)
      - [ ] The fuzz table has no coroutine route: the coroutine path is reached by
            `web_coro_test`, `web_arena_test` and `web_serve_test` only.
    - [x] WEB-6: `http2`'s `call_handler` is `noexcept` with no handler boundary, so a
      plain table's throw terminates there, though `router.hpp` promises a 500 or an
      aborted stream; a coroutine table given to `http2` drops its `awaited_response`.
      Belongs to http2: `plan/phase-13j-exceptions.md`, the item "HTTP/2's per-stream
      table" under E9. The two are one fix: WEB-6 is ticked, citing 13j's item, when
      that item lands (2026-12-14). Closed by 13j's "HTTP/2's per-stream table" (ticked):
      `call_handler` catches around the call (500 before HEADERS, `RST_STREAM` after) and
      awaits an `awaited_response` (`http2_awaited_test`).
    - [x] WEB-7: a target or host the... (done: plan/done/phase-12d-application-libraries.md)
    - [x] WEB-8: no test kills `find_unquoted`'s... (done: plan/done/phase-12d-application-libraries.md)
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
      - [x] `Allow` strings for each trie leaf's method set as constants
            (`detail/allow.hpp`); a table where one path can reach two leaves still builds
            their union in the arena. Callgrind: Clang 953 to 928 instructions per request
            (1.25 to 1.22 times the twin's), GCC 967 to 944; hello_minimal on kvm-x86_64
            415 bytes smaller (`write_allow` no longer linked).
      - [x] Its wall time on a quiet machine (`web_bench`, both dispatchers, before and
            after), for the README's provisional table. Measured by the lead in a quiet
            window (load 0.96): generated 121.8 to 117.8 ns per request, hand-written 92.6
            to 91.1 (ratio 1.32 to 1.29); the README's Benchmarks.
    - [x] A second fuzz table covering Accept negotiation: `web_accept_fuzz` (three
      negotiated groups, one within a Content-Type) against a reference negotiator,
      `fuzz/accept_reference.hpp`, which `web_accept_reference_test` checks.
    - [x] A `created` result with a `Location` field (results cover the statuses only):
      `web::created(value, location)`, the status line and Content-Type from the prepared
      201 head and Location added at run time; a location with a byte no URI-reference
      holds, or no room for it, is a 500 (`web_created_test`, `web_h2_test`).
      - [ ] The location's bytes are checked, not its grammar (`uri::parse` would add
            about 2.3 KB to hello_web, which sends no location): a structurally invalid
            reference made only of URI bytes (`http://[x`) goes out.
  - [x] coroutine handlers (M), decision 0102. (done: plan/done/phase-12d-application-libraries.md)
    - [x] Compile-failure tests for the coroutine handler's rules (no arena parameter, a
      capture or query by reference): `web_coro_refused_0` to `_3`
      (`tests/web_coro_refused.cpp`, case 0 also built into `web_coro_test`), each rule's
      mutation killed.
      - [ ] A body parameter by reference has no case: it needs a body adapter
            (`web-json`), so its test belongs in `web-json`'s refused tests.
    - [ ] A coroutine handler's awaited `vtr::task` callees take coro's default pool
      under GCC (elided into the handler's arena frame under Clang); a way to give them
      the request's arena without an allocator argument on each is open.
    - [x] An adversarial review of the... (done: plan/done/phase-12d-application-libraries.md)
  - [x] the host compositions and `vtr_app` (L). (done: plan/done/phase-12d-application-libraries.md)
    - [x] hello-web gains a route whose... (done: plan/done/phase-12d-application-libraries.md)
    - [ ] The web app rewritten on the router and on the UEFI host (absorbing
      `examples/web-app/uefi.cpp`, its Intel NICs, TLS, mDNS and test services). The split
      (the hello-web self-review, 2026-12-14; about 3.7k lines and 87 CMake tests, images
      and gates), in order:
      - [x] the routes on `web::routes`... (done: plan/done/phase-12d-application-libraries.md)
      - [x] the Intel NICs as a template parameter or a probe, with a footprint gate per... (done: plan/done/phase-12d-application-libraries.md)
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
      - [x] TLS (M to L): how an application asks for HTTPS (a config field or a second... (done: plan/done/phase-12d-application-libraries.md)
        - [ ] A route table's credentials from files on the Linux host (`--tls-chain`,
          `--tls-key` for `web::run`): the application gives them today.
        - [ ] `examples/https/https_app.hpp` still mirrors `converted_of` and its own TLS
          slots rather than using `web_host::https_server`.
        - [ ] `signer_or_panic`'s refusal of a key that is not the leaf's has no test (a
          panic at construction; the spec keeps it as surviving).
      - [x] mDNS and the discard, chargen and bulk services as optional host services with... (done: plan/done/phase-12d-application-libraries.md)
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
      - [x] `libraries/net/web`'s `fetch.hpp`... (done: plan/done/phase-12d-application-libraries.md)
      - [ ] the GEM, Raspberry Pi and kernel boards, later, as add-board work per board.
    - [ ] The UEFI host's `lease_resolver` before a lease (`no_servers` at once) has no
      test; `hello_web_qemu` exercises it after the lease only.
    - [ ] Whether `alloc::arena` (which replaced the removed `arena_ref`, decision 0114) is
      a `frame_allocator_source` (the client's frames from the request's arena under
      GCC): not checked.
    - [x] The Linux host sends no `Date`... (done: plan/done/phase-12d-application-libraries.md)
    - [x] From the web-app router self-review (2026-12-14), one `web` item (S to M). (done: plan/done/phase-12d-application-libraries.md)
      - [x] `OPTIONS *` answers 200 with... (done: plan/done/phase-12d-application-libraries.md)
      - [x] a method no standard defines... (done: plan/done/phase-12d-application-libraries.md)
      - [x] the wall clock: a `State` with `std::int64_t unix_time() const` gives the... (done: plan/done/phase-12d-application-libraries.md)
        - [ ] That a table without a clock has no `unix_time()` is a compile-time
          property (`static_assert`s in `web_test`); no mutation of the `requires` clause
          builds, so it has no mutation entry.
      - [x] a light absolute-form splitter... (done: plan/done/phase-12d-application-libraries.md)
    - [ ] `uri`: `parse_target` built on `split_absolute_target` plus a host parse, so the
      grammar has one implementation (today the fuzz differential holds the two equal);
      when `uri` next changes.
    - [ ] `router::unix_time()` takes the first state that is a `wall_clock` silently: a
      `static_assert` that at most one is, replacing the "first clock wins" test.
  - [x] a run command, tools/run.py, and a serve mode in `qemu_run.py` that boots an image... (done: plan/done/phase-12d-application-libraries.md)
    - [ ] `--host uefi-aarch64` is not booted by a test (its command line is unit-tested):
      add `run_serve_uefi` to the `qemu-aarch64` preset once a TCG boot fits its minute.
    - [x] The hello-web example's entry... (done: plan/done/phase-12d-application-libraries.md)
  - [ ] Responses use prepared heads (the owner, 2026-12-15; decisions 0028 and 0048). Today
        neither `web` nor the web-host sets a prepared set, so every head is built per
        request (status digits by a `% 10` loop, the reason phrase looked up, `Server` and
        `Content-Type` written field by field), on HTTP/1.1 and HTTP/2 alike. The route
        table is a type and each handler's result type lists every outcome, so the heads
        are known at compile time:
    - [x] per (handler, outcome), a `constexpr` `http::prepare_response` image (status
          line, `Content-Type`, `Server` when the name is a constant, the host's always
          fields) and its `http2::prepare_response` HPACK image, one shared image per
          distinct (status, content type, fields) across the table: the router prepares
          one text head (status line and the default `Content-Type`) per status its
          routes declare (`web/detail/heads.hpp`), lists them as `prepared_heads`, and
          HTTP/2 sends a listed head as its HPACK image (`http2::head_pairs`);
          `web_heads_test`, `web_serve_test`, `web_h2_test`, `http_heads_test`,
          `http2_heads_test`.
      - [ ] `Server` and the host's always fields stay run-time fields: the server name
            is a run-time config string and always_fields a run-time view; a head with
            them needs the name as a type (a host template parameter).
      - [ ] a body type's own `Content-Type` (web-json's `application/json`, a
            `body_writer` specialization) and a handler that binds the response get no
            prepared head: their heads would come from the body type (web-json is
            another worker's component).
      - [ ] hello_minimal grows by 677 bytes on kvm-x86_64 (`.rodata` +448: six
            HTTP/1.1 images; `.data` +144: the head table; `.text` +96 net:
            `use_text_head`), which the brief asked not to happen: a program without
            HTTP/2 still pays for the HTTP/1.1 images it now sends. Smaller: drop the
            refusal heads, or keep the images and not the table.
    - [x] at run time only what varies: `Date` (formatted once a second and shared),
          `Content-Length` (through `charconv`), per-request fields such as
          `Retry-After`, and the body; the built-in refusals (400, 404, 405 with `Allow`
          for the path's routes, 406, 415, 501) prepared the same way: the router's
          400, 404, 405, 413, 415, 500 and 501, each predicate's failure status (406
          for `accepts`) and its OPTIONS 200 use their heads; `Allow` and `Retry-After`
          stay added fields; http's run-time head now writes `Content-Type` before
          `Server`, so a prepared head is the same bytes.
      - [ ] `Date` is still formatted per response (`http::date_field`), not once a
            second and shared.
    - [ ] evidence: `http_bench`/`web` benchmark requests per second and bytes written
          per head before and after, on a quiet machine; `footprint.py diff --symbols` on
          hello_web and hello_web_https (the read-only images against the head-building
          code removed); the twin and curl tests unchanged byte for byte on the wire;
      - [x] `footprint.py diff --symbols --base main` on kvm-x86_64: hello_web (which is
            the HTTPS and HTTP/2 image) +2951 bytes (`.rodata` +3168: ten HTTP/1.1 and
            ten HPACK images and the pair table; `.text` +1408: the router's `invoke`
            inlined twice, +842, and HTTP/2's lookup in `write_head`, +329), no
            head-building code removed (the run-time path stays for the heads not
            prepared); hello_minimal +677 (the gap above). The twin (60 cases) and
            `hello_web_linux` pass unchanged; the HTTP/1.1 wire order of `Server` and
            `Content-Type` changed (`Content-Type` first), which neither checks.
      - [x] prepared heads: http_bench before/after on a quiet machine, under the lock
            (`http_bench` "minimal GET, keep-alive, prepared head" against "minimal GET,
            keep-alive"; the lock did not grant at load about 11 while two workers
            built, and the run was stopped). Measured by the lead in a quiet window (load
            0.97 to 1.34, `collect.py --ab`, Clang 20): minimal GET keep-alive 471.9 ns
            before the change and 474.9 after with a run-time head, 445.5 with the
            prepared head (6.2% less per request); the other rows within 2%. In the http
            README's Benchmarks.
    - [x] after HTTPS and HTTP/2 are in hello.cpp (12g (f)), since it changes the same
          server paths.
  - [ ] filters on routes and groups, as a compile-time chain (S to M);
  - [ ] an OpenAPI document generated at compile time from the route types (M, optional);
  - [ ] static files on `fat`, with conditional (RFC 9110 13) and range (RFC 9110 14)
    requests. These are the first application that uses storage. Each is a catch-all
    route;
  - [ ] server-sent events;
  - [ ] multipart form data (RFC 7578);
  - [ ] in the client, redirects and cookies (RFC 6265);
  - [ ] HTTP caching (RFC 9111), last.
  - [ ] Health endpoints in `web` (liveness and readiness) that Aspire's health checks
        can probe.
- [x] `web`'s routing as fast as hand-written dispatch (the owner, 2026-12-16): the
      generated router takes 1.035 (Clang 20) and 1.026 (GCC 14) of the instructions of a
      hand-written dispatcher of the same 14 routes with the same duties (README
      "Benchmarks"; it took 1.07 and 1.08, and 1.25 against the bare twin), and an
      `accepts` group rates the Accept field once per request; hello_web's images shrank.
  - [x] The analysis: `plan/reviews/2026-12-16-web-routing-perf.md`, where the time goes
        per request (callgrind, both compilers) and the changes ranked, each prototyped
        in a scratch copy and measured; the items measured and not proposed are WRP-7.
        Given the router's duties, the twin is already 1.03 (Clang) and 1.09 (GCC) of the
        router in instructions; WRP-1 to 5 together take the router from 931 to 689
        instructions a request (Clang) and 927 to 715 (GCC).
    - [ ] Not measured (WRP-8):
      - [x] hello_web's kvm-x86_64 and qemu-aarch64 images: with WRP-1 to 4, -655 B
            (`.text` -752) and -396 B against main (`footprint.py diff --symbols`);
            hello_minimal, which routes with no predicate, unchanged on both;
      - [x] the query pass: `web_bench`'s `/search` requests (a `query_is` taking and
            refusing), 1,180 and 929 instructions generated against 1,084 and 848 for the
            twin with duties (Clang; GCC 1,126 / 888 against 1,061 / 869);
      - [x] the Host predicate: `/admin` with a Host taking and refusing, 980 and 667
            against 872 and 571 (Clang; GCC 912 / 651 against 807 / 579);
      - [x] wall time on a quiet machine: Clang, under the lock at load 0.97 to 1.00
            (2026-12-16), generated 107.8 ns a request against 98.9 for the twin with
            duties (1.09) and 84.6 bare (1.27), in the README.
        - [ ] GCC's wall time: linux-gcc is a debug preset, and the README's GCC
              instruction counts come from a one-file `-O2` build that has no target;
              an optimized GCC `web_bench` is needed first.
  - [x] The changes the owner picks from it, with `web_bench` instruction numbers.
        Picked (the owner, 2026-12-16): WRP-1 to WRP-4 and WRP-6, the goal being
        compile-time routing that comes close to hand-written routing. Done when, against
        WRP-6's twin with the same duties, the router is within a few percent of its
        instructions on both compilers and hello_web's images do not grow.
    - [x] WRP-1: an Accept value rates a negotiated group's types in one pass, once per
          request (`match_accepts`; `match_accept` its one-type case, the error page's two
          types one call, tchar a bit table). Instructions per request: Clang 1,064 to 922
          (the twin with duties 994 to 853), GCC 1,032 to 934 (955 to 855); the Accept
          requests 2,728 to 1,866 and 5,316 to 3,231 (Clang). hello_web -264 B on
          kvm-x86_64 and -116 on qemu-aarch64; hello_minimal unchanged. Equal to main's
          `match_accept` on two million random values (a scratch run), and to the
          reference on 20,000 in `web_accept_reference_test`.
    - [x] WRP-2: the router compares field names, a Content-Type's media type and a Host
          against its constants a word at a time (`equals_lower`: the constant's words and
          letter mask built while compiling; the predicates already refuse a capital in a
          constant, and `lower_text` makes one a compile error). Instructions per request:
          Clang 922 to 873 (the twin, given the same compare, 853 to 801), GCC 934 to 881
          (855 to 803); a JSON POST 717 (Clang). With WRP-1, hello_web -400 B on
          kvm-x86_64 and -228 on qemu-aarch64 against main; hello_minimal unchanged.
    - [x] WRP-3: the matcher's and binder's fold lambdas are inlined where called
          (`VTR_WEB_FOLD`, always_inline). Instructions per request: Clang 873 to 845, GCC
          881 to 841 (the twin unchanged, 801 / 803). `compile_time.py` at 200 routes,
          before and after (load 2 to 4): GCC 12.5 to 12.2 s, `.text` 104,884 to 98,338
          B; Clang 14.5 to 13.7 s, 91,974 to 89,586 B. hello_web against main with WRP-1
          and 2: -655 B on kvm-x86_64, -396 on qemu-aarch64; hello_minimal unchanged.
    - [x] WRP-4: the prepared heads list the handlers' statuses first (`head_code_set`),
          so `use_text_head` finds a 200 first. Instructions per request: Clang 845 to
          829, GCC 841 to 824 (the twin 801 / 803: 1.035 and 1.026); `GET /` 423 against
          387 (Clang). hello_web and hello_minimal unchanged by it on both images.
      - [x] The order is guarded: `web_heads_test`'s "a plain table lists its handlers'
            200 before the router's refusals" checks the first prepared head (a
            constexpr value checked at run time, so the mutant builds), and the
            reordering mutant is killed (`libraries/net/web/tests/mutations.json`).
      - [ ] The forced-inline folds are guarded by nothing a behaviour test sees (an
            instruction-count ratchet, `plan/tools.md`, would).
    - [ ] WRP-5: a single-pass Accept scanner on top of `match_accepts`: -11 / -14 a
          request, +555 / +198 bytes; for Accept-heavy tables only. Not picked (the owner,
          2026-12-16): left open, to be reconsidered if a table where Accept negotiation
          is the common path shows it in a measurement.
    - [x] WRP-6: `web_bench` has a second hand-written twin with the router's duties (the
          501, the '%' scan, a counter per refusal checked against the router's, a
          prepared head for every status), and routes and requests for a `query_is`, a
          `host` and a repeated Accept field (14 routes, 38 requests). Instructions per
          request: Clang 1,064 against 994 (1.07; the bare twin 859, 1.24), GCC 1,032
          against 955 (1.08; bare 824, 1.25).
- [ ] External test evidence (`plan/rules.md`, GAP-35 to GAP-37): JSONTestSuite for
      `json`; the Canterbury and Silesia corpora for `compress`; a headless-browser
      harness, which GAP-4's discovery and the Bluetooth page need.
