# Phase 19: APIs from their examples, the web

The part of [phase 12m](phase-12m-apis-from-examples.md) for the web stack: `web`, `http`,
`http2`, `http3`, `qpack`, `quic`, `web-json`. 12m says how an item runs and when a component
has reached its goal; it holds here unchanged.

**Reached when** every component below meets 12l's rubric, or the lead closed its item with
the reason.

## Items

### Batch 3, the web stack (from phase 12m)

- [x] `json` ([guide](../libraries/formats/json/USAGE.md)): enumerations by their names
      (`json::names`, `json_names.cpp`), and memory of the right size declared from the
      struct (`json::room<plan, 512>`, `json_board.cpp`). The earlier target is
      `json_first.cpp` now (decision 0255). For: a program that takes JSON from people and
      other programs, and knows what should be in it.
      - Holds 1: no size is worked out by hand, and an enumeration is one function.
      - Holds 4: settings, lists, maps and enumerations, with a heap and without; what is
        missing (a tree, comments) is said on the guide's first page.
      - Holds 2: a mistake is one call from its line, its place and a text, and a type
        that cannot be read is named when it is compiled.
      - Holds 3: the member's type chooses the heap (`std::string`, `std::vector`) or the
        caller's memory (`std::string_view`, `std::span`).
      - Holds 5: no example reaches inside the library or works around a defect.
  - [ ] `json::names` refuses a forgotten value when it is compiled, as `list_errors` does
        (`core/detail/enumerators.hpp`); and `json_number_test` no longer names the last
        error code.
  - [x] `json::read<settings>(text)` fills `std::string`, `std::vector` and `std::map`;
        `json::members()` takes the names from the struct, and `or_default` lets a member
        with its default be absent (decision 0255 items 1 to 5).
  - [x] `place_of` and `explain` give the line and show it; `to_text` and `string_sink`
        write to a `std::string`, and `writer_options::indent` indents (decision 0255).
  - [x] `find`, `more`, `read_next`, `read_at` and `each` take parts of a text.
  - [x] `json::most_memory<T>(bytes)` bounds what a stranger's text can fill, held by
        `json_memory_test` to every byte asked of `operator new`.
  - [x] The reader hands a number out only when what ends it is there; `-3` of a cut-off
        `-3.5` was one (branch `usage-formats`, 2026-12-24; `json_reader_test`).
  - [x] `basic_writer::value` of a `__float128` does not compile, whatever the compiler's
        options (`json_gnu_test`; `log`'s is open in Batch 1).
- [x] `uri` ([guide](../libraries/net/uri/USAGE.md)): a site checked once at the start,
      and one part of an address exchanged or left out in one call; graded shippable. Its
      examples are uri_links.cpp and `uri_login.cpp` (decision 0255).
      - [x] `const uri::site home("https://shop.example/");` throws at the start for a
            misspelled address and says what is wrong with it; `home.within(link)` keeps a
            link on it (`uri_text_test`).
      - [x] `uri::with_host(link, "cdn.example")` exchanges the server; the old port, name
            and password go with the old host (`uri_text_test`).
      - [x] `uri::without_fragment(link)` in place of the example's `find('#')`
            (`uri_text_test`, `uri_links_runs`).
      - Holds 1: the first program is one call for each question, with no memory to size.
      - Holds 3: the same calls serve a server, a crawler and a board; only the memory for
        the results is the program's choice.
  - [x] `with_query`, `with_path`, `encode` and `normalize` put an address together, also
        from a span of parameters, into a `std::string` or an arena (decision 0255 items
        12 and 13).
  - [x] `same_origin` and `resolve_same_origin` say whether a link stays on the site, held
        to a real browser's answers by `uri_browser_test` (items 15 and 16).
  - [x] `explain` shows the place and the reason of a refusal, never a password (item 17).
  - [x] `text`, `host()` and `userinfo()` replace the steps through `decode` and
        `parse_authority` (item 18).
- [x] `field-coding` ([guide](../libraries/net/field-coding/USAGE.md)): `writer` cannot
      leave the buffer, and `read_integer` and `read_text` read one after another
      (decision 0255 items 19 to 22). Shippable, as a fresh reader graded it;
      `field_coding_write.cpp` is the target example. `hpack`, `qpack` and the calls that
      they use are not edited.
- [ ] `hpack` and `qpack` on `field-coding`'s `writer`, or numbers that say not to:
      `insn.py` and `footprint.py diff` of `hello_web` before and after. They still check
      sizes by hand and write through pointers. The Linux lead decides (decision 0255).
- [ ] `web-json` ([guide](../libraries/net/web-json/USAGE.md)): the API and one line that
      serves it, and an error from inside a function as readable as the library's. Target
      example: examples/web_json_target.cpp (new): today's `house.hpp` and a `main` of
      three lines. Most of what is left is `web`'s and `platforms/web-host`'s, so it waits
      for phase 12g or is agreed with the Linux lead (the questions of decision 0255).
      - `static vtr::fixed_buffer_pool<16384, 64> requests;` breaks 1: wanted `web::run`
        as a library that a program outside this repository can link, and which listens to
        this machine only unless told otherwise. First, because half of the first program
        is this.
      - `return web::insufficient_storage();` breaks 2: wanted
        `return web::problem{"no room for a ninth", ""};` with a status.
      - "Only the body's own `check()` is asked" breaks 4: wanted that each member's is,
        with its pointer, `/wishes/3/wanted`.
      - Holds 3: a list's type, its bound and a route's limit are each one word in the
        struct or the route.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] A body's `check()` is asked before the function, and what it finds is a 422 with
        its text and pointer; a public `check()` of another form does not compile
        (decision 0255 item 24).
  - [x] `std::string`, `std::vector`, `std::map` and `std::span` in a body, a full heap a
        503, and `std::vector`, `json::bounded` and `std::array` as results (items 23,
        25).
  - [x] `web::testing::ask(app, "GET", "/rooms")` tests a table without a server (item
        26).
  - [ ] A list as the whole body, `[...]`, is refused when it is compiled.
  - [ ] With g++-14 and `-fsanitize=undefined`, a table with a `{...}` path does not
        compile: "non-constant condition for static assertion", from
        `libraries/net/web/include/vtr/web/detail/table.hpp` (found 2026-12-25; Clang is
        fine). It is `web`'s, the Linux lead's.
- [ ] `http2` ([guide](../libraries/net/http2/USAGE.md)): a client whose response bodies are
      read in pieces, as `http`'s are, over the same buffers as the server; one call that
      serves a handler over both versions.
      Target example: examples/http2_target.cpp (new): the station served over HTTP/1.1
      and HTTP/2 by one call, and asked for a log of a million rows by the client, read as
      it comes, with no storage sized in advance and no buffer size chosen for the client.
      - `vtr::http2::serve(*h2, executor, executor, connections, answers, handler, h2_config,`
        breaks 1: wanted `http2::serve(listener, handler)`, the rest defaulted (as `http`'s
        item).
      - `executor.spawn(vtr::http::serve(*h1, executor, executor, connections, answers, handler, h1_config,`
        breaks 1: wanted one call for both versions, given a TLS listener.
      - `std::vector<std::byte> room(paths.size() * 65536); // each body's, 64 KiB` breaks
        4: wanted a response body read in pieces, as `http::client::read` does.
      - `vtr::paged_buffer_pool<> client_buffers{16384 + 9}; // a whole frame and its header`
        breaks 5: wanted the client taking frames in pieces as the server does, or a
        failure that says why.
      - `const char* said(http2::outcome result) {` breaks 2: wanted `to_string(outcome)`.
      - "A streamed write that finds no response buffer is not answered" breaks 5: wanted
        the stream reset, or answered 503 before its head, at once and counted.
      - Holds 3: the simulator, the pools, the limits and the handler kinds are a type or
        a field away, and the handler is `http`'s.
- [ ] `http3` ([guide](../libraries/net/http3/USAGE.md)): an HTTP/3 server that is a call
      and a certificate, its QUIC endpoint (slots, TLS factory, ALPN, stream counts) made
      by the library for HTTP/3.
      Target example: examples/http3_target.cpp (new): the station served over HTTP/3 from
      a PEM certificate and key, in about fifteen lines, with no QUIC storage, slot,
      factory or stream count written by hand, its handler's row writes gathered into
      DATA frames, and tested by one call on simulated datagrams.

  Its whole text: [plan/adhoc/phase-19-details.md](adhoc/phase-19-details.md).
- [ ] `web` ([guide](../libraries/net/web/USAGE.md)): `web::serve<site>(state, at)` in the
      library, so that a routed program outside the tree does not repeat `http`'s setup;
      text answers formatted into the arena; state that wakes its events routes.
      Target example: examples/web_target.cpp (new): the lamps, their switch and their
      changes in thirty lines, with no pool, no `snprintf` and no polling loop.
      - `vtr::http::serve(*listener, executor, executor, requests, answers, app, config,
        stats, connections, stop.token())` breaks 1: wanted `web::serve<site>(net, home)`,
        which `web-server` has now (0261, C): the guide's first program is to use it.
      - `return std::string_view(home.lamps[id].on ? "on\n" : "off\n");` breaks 1: wanted
        a result that takes the literal.
      - `size += each.name.size() + std::strlen(": off\n");` breaks 1: wanted
        `web::text(arena, "{}: {}\n", ...)`, the size found by the writer.
      - `} else if (quiet == 150) {` breaks 4: wanted an events route that sends its own
        keep-alive comment, so a vanished client is found without code in each handler.
      - `#include <vtr/web/testing/ask.hpp>` breaks 3: wanted `ask` in `web` itself.
      - `if (!co_await loop.sleep_for(vtr::time::milliseconds(100), events.stop()))`
        breaks 4: wanted a change that wakes every listener.
      - "The reason phrase of a status that `http` does not name" breaks 2: wanted every
        RFC 9110 reason, `http`'s `reason_phrase`.
      - "A coroutine handler that streams its response" breaks 4: wanted a route that
        writes its answer in pieces, as `http`'s streaming handler does.
      - Holds 5: the examples reach into no `detail/` and work around no defect.
- [ ] `http` ([guide](../libraries/net/http/USAGE.md)): a server started from a listener
      and a handler, with named body and response types, and a client that fetches a URL
      and keeps its answer's head itself. Target example: examples/http_target.cpp (new):
      the word counter, the report and the station's two questions in fifty lines, with
      no pool sized by hand, no template over unnamed types and no arena for the client.

  Its whole text: [plan/adhoc/phase-19-details.md](adhoc/phase-19-details.md).
- [ ] `qpack` ([guide](../libraries/net/qpack/USAGE.md)): a table from one object, buffers
      with lengths, a section written whole, streams whose cut instructions and owed
      acknowledgments the library keeps, and the blocked-stream limit counted. Target
      example: examples/qpack_target.cpp (new): today's three responses in thirty lines,
      with a section that arrives early, and no check a copied program can leave out.

  Its whole text: [plan/adhoc/phase-19-details.md](adhoc/phase-19-details.md).
- [ ] `quic` ([guide](../libraries/net/quic/USAGE.md)): a client and a server each one
      object over today's sockets, streams that a coroutine awaits, storage sized by the
      config, and a close reason that says itself. Target example:
      examples/quic_target.cpp (new): the thermometer and both clients in forty lines,
      with no template argument, no C-style callback and no cast.

  Its whole text: [plan/adhoc/phase-19-details.md](adhoc/phase-19-details.md).
