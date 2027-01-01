# Phase 12i: The application framework

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Added on 2026-12-23 from `plan/adhoc/app-host-proposal.md`, which the owner asked for
that day ("the proposal should turn the framework from a toy into something properly
usable"). It comes after the performance loop and the virtual machines, as M9 (the owner's
request of 2026-12-28; until then it was the milestone right after M5, M5b).

The design, the reasons and the alternatives are in the proposal; each item below names
its section. The state in which the last session left it is in
[the handover](briefs/linux-lead-handover.md).

**Reached when** the collector (item 1) builds from one source as a Linux process, a UEFI
image and a twin, and as a Windows program once phase 22's Windows web host exists; its tests
cover each need B1 and B2 claim, each with a failure case; it includes no host header and
has no `#if` for a host; and a person or a fresh session follows the guide (item 8) from
an empty directory to a running service with authentication and a background job, using
only the documentation, with what stopped them fixed (the proposal, "How it would be
accepted").

## Items

In the proposal's order ("Order").

- [x] 1. The collector's source, in examples/collector/, written as a specification, as
      its author would want to write it ("The second application"): readings POSTed as
      JSON and in batches larger than memory, tokens with user and operator roles, a list
      by device and time range, a streamed export, a live feed for authorized users, a
      background job that drops old readings and forwards summaries by HTTPS POST, its
      own `/metrics` counters and log lines, and its settings read at start. It keeps its
      readings in memory: storage that survives a restart is 12e's (M18). The
      specification is `examples/collector/README.md`, with the source in
      `examples/collector/collector.cpp`; neither is in a build.
- [x] 2. A decision record amending decisions 0104 (host options), 0108 (items 8 to 12,
      the NTP clock), 0116 (amendment A1, the host view and metrics) and 0117 (which
      events routes are allowed), for A1 to A3 and B1's second item. It also settles the
      rule for a failing service: the proposal's is that a service whose `run` throws is
      logged and stops the program, unless it catches the failure itself. Landed as
      decision 0286 (`design/decisions/0286-a-framework-for-applications.md`), proposed
      until the owner accepts it; each of the four records carries the amending entry.
- [ ] 3. B1, what is wrong ("B1: fix what is wrong"), each with a test that fails today:
  - [x] One rule for bodies: a handler gets a body only through a parameter that asks for
        one (a described type, `web::body_bytes`, `web::body_reader&`), so what it sees
        never depends on another route; adding a JSON route no longer empties the body
        another handler reads. Landed: `web::body_bytes` and `web::body_reader&` in
        `vtr/web/request_body.hpp`; the request a handler binds has an empty body in every
        table.
    - [ ] Its cost on a route without a body parameter:
          `tools/footprint/footprint.py diff --symbols hello_web,hello_minimal -p
          kvm-x86_64 --base 51cbf6582` measured hello_web `.text` +4608, `.rodata` +2464,
          symbols +4512 (2,046,267 -> 2,050,779 bytes; 3201 -> 3208 names) and
          hello_minimal `.text` +704, `.rodata` +2416, symbols +690 (787,597 -> 788,287).
          hello_web's largest changes are `watch_peer` +2553, `body_reader::read` +2160,
          old `watch_peer` -1874, `pause_watch` +1086 and router dispatch +1040 / -1027;
          hello_minimal's growth is `reason_phrase` +412 and `reason_of` +310. The diff
          covers the whole batch (watch and body features, reason phrases), not the body
          rule alone; the body rule's share is not separated and is not zero. Measuring
          that share wants a diff at the commit that introduced the rule, before the
          watch and 401 changes stacked on the same images.
          `qemu-aarch64` was not measured. The two `hello_inlined_linux` entries in
          `examples/hello-web/tests/mutations.json` (`invoke.hpp`'s `apart` and
          `call_apart`) are expected survivors under linux-clang after the larger
          dispatch.
  - [ ] Events routes can refuse, as an ordinary response from a filter before the head;
        decision 0117's early head stays; events routes gain captures.
  - [x] A valid 401: `web::unauthorized<"Bearer">` names its challenge at compile time,
        the bare forms are gone, and every standard status the framework answers has its
        standard reason on the status line and as a body. Landed: `web::unauthorized_t`
        carries the challenge and answers `WWW-Authenticate`; `web::status_of<401>` and
        `web::unauthorized()` are refused; `http::reason_phrase` and `respond.cpp` span
        the standard statuses.
  - [x] The peer watch covers requests with a body (WEB-4's open part): a request's
        handler stops when its peer drops or half-closes during the upload, after the body
        or while a streamed body is read, and a pipelined next request ends the watch
        without stopping it; chunked bodies included. Landed: `watch_peer` reads into the
        buffer's spare room without taking the body away, the body reader pauses it around
        its own reads, and `respond_awaited`, `start_watch` and
        `body_reader::buffered_state` share the buffer; a failed read leaves the buffer
        and body intact (decision 0102 item 8 amended). Tests: `http_awaited_test`,
        `http_mixed_test`, `http_pulled_test`, `web_serve_test`.
  - [ ] The README describes fallbacks as they are, and a fallback no longer hides a 405.
- [ ] 4. A1, one composition class with the application in it ("A1: one composition
      class"): one template replaces `bundle`, `option_services` and `run_with`, over a
      host type (sockets, listeners, entropy, DNS servers, the boot time, the ready line,
      start and stop).
  - [ ] Parts connect themselves (`connect(set)`); options state what they require, and
        one check in the set replaces each host's assertions.
  - [ ] A state object given to `run` may be a service: `run(io::cancel_token)`,
        `connect(set)`, `metrics_name` and `metrics()`, each optional, found by shape and
        free when absent; the host's own parts report metrics the same way, and
        `server_metrics` and its `fill_*` functions go.
  - [ ] Host services a handler or service names, built only when named: `app::timers`,
        `app::logger`, `app::connector`, `app::datagrams`, `app::random` (`web::client`
        is item 5's).
  - [ ] Settings: `app::config<T>` from a described type (on Linux a JSON file, then the
        environment, then flags; on UEFI a file on the boot volume until 12b's
        configuration store; in the twin from the test); a member with no default that is
        not given stops the program naming it. The server's limits and timeouts are read
        the same way.
  - [ ] One NTP part for both native hosts, and Linux's NTP, mDNS and test-service parts
        as templates over the host type's sockets, for Windows.
  - [ ] Accepted when no root names an option other than the server's own, the simulated
        and UEFI hosts instantiate the same class, hello-web's tests pass unchanged but
        those naming the replaced types, and `footprint.py` numbers for `hello_web` and
        `hello_minimal` before and after show no growth, or explain it.
- [ ] 5. B2, what every service needs ("B2: what every service needs"):
  - [x] Filters: a function with a handler's binding rules whose value the routes under
        it bind, whose outcome is the response with the body never read, that may be a
        coroutine; a handler taking `const caller&` outside such a group does not compile;
        a group without filters has no code for them. This replaces 12d's "filters on
        routes and groups" and `research/web-minimal-api.md`'s `before`/`after` sketch;
        `after` is left out until something needs it.
    - [ ] A filter makes a table's code three times as large, and its compile 1.6 to 1.8
          times as long. 50 routes, `compile_time.py OUTDIR 50 --filters N`: GCC 14 31,994
          B without, 100,256 B with one, 121,917 B with three; Clang 20 25,967, 91,753 and
          119,885 B. The matcher is made once each for the first step, the filters and the
          handler, and a filter's call once for each route. A dispatch that all steps
          share would make each once. No limit is agreed yet.
    - [ ] In a table in which no route takes a body, the server reads a request's body
          before a filter is asked (`web`'s README).
    - [ ] An events route cannot stand behind a filter: it does not compile.
    - [ ] A filter cannot redirect (to a page to sign in on): it refuses with a 4xx or 5xx
          alone, until results have the redirects below.
  - [ ] Errors in one form: a result's alternatives may be any type with a status and a
        body, `web::problem` (RFC 9457) ready-made, and one state object may write every
        refusal (`web::problem_errors{}`).
  - [x] `web::field<"name">`, a header field by name.
  - [ ] Parameters: `web::required_field<"name">`,
        `web::cookie<"name">`, `web::form<T>`, enums and `double` in queries, a body on
        DELETE.
  - [ ] Results: `web::see_other` and the other redirects, `web::accepted`,
        `web::bytes{data, "image/png"}`, and decision 0115's response fields.
  - [ ] Streamed responses: `web::response_writer&`, under an events route's
        back-pressure, its head sent on the first write.
  - [ ] An outgoing client, `web::client`, replacing the fetcher: any method, fields, a
        body, HTTPS with certificate checking, a deadline per request, kept-open
        connections. Trusted roots in an image need a decision record of their own.
  - [ ] Stopping cleanly: the listener closes at once, running requests get a configured
        time, then are cancelled; services stop after requests; health reports "not
        ready" from the start of the stop.
  - [ ] Testing: a public `vtr/web/testing/`, calling the route table directly or running
        the application in the twin with a client; `web::as<repository>(fake)`.
  - [ ] Accepted when an application that uses none of B2 is no larger, and filters,
        tokens and the HTTPS client have had an adversarial review of their own (token
        comparison in constant time).
- [ ] 6. A2, the clock moves to `ntp` ("A2"): `web::wall_clock`, `wall_time`,
      `time_quality` and the time status types become `ntp::`; `time_page.hpp` and
      `time_json.hpp` move to `platforms/web-host/`; `web` keeps `date_source` and builds
      without `ntp` and `timebase`.
- [ ] 7. A3, `vtr::app` below `web` ("A3"): platforms/app-host/, namespace `vtr::app`,
      with the names the proposal's table gives it (would a program with no HTTP server
      want it?); a check in `tools/check-deps/rules.json` fails when `app-host` includes
      `vtr/http/` or `vtr/web/`. Every renamed symbol's footprint `--forbid` and every
      mutation spec's quoted text change in the same commit, each `--forbid` shown to
      fail once on an image with the feature ("Cost and risk").
- [ ] 8. A guide from an empty directory to a running service with authentication and a
      background job, tried by a person or a fresh session using only the documentation.
- [ ] 9. The collector is compiled. Nothing builds `examples/collector/collector.cpp`
      today, so no change to a library can break it, and it can be wrong without anybody
      seeing it. Building it as it stands takes:
  - [ ] the 11 headers it includes that don't exist: the eight under `vtr/app/` (items 4
        and 7), `vtr/ntp/wall_clock.hpp` (item 6), `vtr/web/problem.hpp` and
        `vtr/web/response_writer.hpp` (item 5);
  - [ ] from item 5 also `web::accepted`, and an events route behind a filter, which
        doesn't compile today;
  - [ ] the source held against what has landed in another shape than it asked for:
        filters, `web::field` and `web::client` are there, and were never compiled with
        it;
  - [ ] a `CMakeLists.txt` with the Linux process, the image and the twin.
  - [ ] Sooner, a worker's proposal and not tried: the parts that need none of the
        missing names (the store, the token check, the batch's lines) go into a header of
        the example that a test compiles now, and the file says at its top which part is
        still a specification.

B3, what many services need, stays in M18 in the phases that hold it (11e, 12b, 12d);
its order is recorded in 12d.

- From phase 11, HTTP/2 with HPACK, flow control, stream limits and prioritization:
  - [ ] The client on the HTTP/1.1 client's request API and send path, once the pipelining
        section below lands (today `http2::client::exchange` has its own). The pipelining
        section has landed (decision 0052); the move is not small (a request handle over
        streams instead of byte positions, timing per stream), so it stays a separate
        item: `pipelined_client::request`'s API and `request_timing` are the shape to
        follow.
    - [ ] Not started in the batch that added `request_timeout`, for its size and its
          evidence: `pipelined_client` is 1,516 lines (`pipeline.hpp` and
          `detail/pipeline_read.hpp`) over one byte stream; the HTTP/2 handle needs the
          same waits (a `Waits` wait queue, which changes `http2::client`'s template
          parameters and its seven callers' types: the http2, web and web-json tests,
          `examples/https/https_h2.hpp`, hello-web's `twin_https.cpp`), a reader that
          hands each stream's events to its handle (headers, DATA pieces under the
          stream's window, trailers, resets, GOAWAY), bodies sent under the stream window
          from `write`, `write_borrowed` and leases, and `request_timing` per stream.
          `exchange` is then a loop over handles, its API kept. The real-peer test needs
          an HTTP/2 server this machine lacks (no nghttpd, nginx or Python `h2`; curl is a
          client and h2spec tests servers): installing one under `~/.local/opt` is a
          third-party dev tool, so a decision record first. What would let it be done:
          that decision record for an HTTP/2 server peer (nghttp2's `nghttpd`), then the
          handle API as a batch of its own.

### The router's trie over the path's characters (the owner, 2026-12-25)

- [x] "ask a sub-agent to look at optimizing the trie implementation. i think it should
      treat it more as a string than a URL that it needs to split by path. i want it to be
      extremely efficient, at compile time." Later the same day: "look for ways to do it
      that aren't a trie too. one might need to switch() on the path's length and only
      test a few bytes to disambiguate, then validate by comparing the full string. not
      sure how that works with variable-length items, maybe they get separated into
      sections. just an idea, i expect you to find the best." Landed as decision 0259: a
      switch on the path's length, a byte where several routes have it, one comparison;
      routes with captures in sections. A route is found in 65 instructions instead of 217
      on hello-web's table (Clang); an image with two routes grows by about 1 KB
      (hello_minimal, itemised in the record), hello_web shrinks a little.
      Claude's reading: the compiler works out how to tell the paths apart, and the code
      that comes of it does as little as possible for each request; what the compiler
      needs for it is measured too and does not grow without a reason. What a table
      accepts, refuses and answers stays (decision 0101 items 2 to 9).
  - [x] The code in the tree timed on a quiet machine (2026-12-25): a hit on hello-web's
        table takes 9.4 ns instead of 18.9 with Clang, 9.6 instead of 22.9 with GCC; on
        200 routes 32.0 instead of 61.3, and 33.7 instead of 56.6. All kinds of path are
        in decision 0259, `web_bench` in web's README. Escaped paths on 200 routes with
        Clang are level with before (96.1 against 93.2).
  - [x] A HEAD route and a GET route whose patterns cross stay as they are (the PC's lead,
        2026-12-25): with HEAD `/{a}/x` and GET `/x/{b}`, HEAD `/x/x` goes to the GET
        route, since a text comes before a capture whatever the method; so it did before
        decision 0259, and decision 0101 item 4 lets the pair compile.
  - [ ] `web_match_tables_test` checks for each escaped path that it is answered as its
        decoded form is, which needs no reference (the matcher's self-review).

### From the whole-repository review (placed by the lead, 2026-12-23)

Each waits until the items above have settled the file it changes.

- [x] Body routes are matched twice (WR-N13, S): documented at
      `libraries/net/web/include/vtr/web/router.hpp`, line 399 at the review. Closed
      without the change (the PC's lead, 2026-12-25): with decision 0259's matcher the
      first pass costs 130 instructions, 2% of a request head's parse (267 with Clang and
      274 with GCC before), and keeping what it found would put that in the coroutine's
      frame for every body route. What would change this: a match that is only a route's
      number and its captures.
- [ ] The host wiring is written once per host, and the Linux host runs on one thread
      (WR-H10, M; not checked line by line). Items 4 and 7 redraw the hosts; after them,
      read the hosts again for what is still repeated and whether the Linux host needs
      more than one thread.

## The owner's part

What waits for the owner, and holds up nothing.

- From phase 12i, 1. The collector's source, in examples/collector/, written as a specification, as its author would want to write it ("The second application"):
  - [ ] The owner's answer to the proposal's question 2 ("What do you picture people
        building with this?"): the collector is Claude's guess at a typical service; a
        real one named by the owner replaces it, and one with no web server brings
        `app::run` into scope.
