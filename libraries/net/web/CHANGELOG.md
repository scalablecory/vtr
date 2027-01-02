# Changelog: web

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Changed (decision 0295): a request's arena without memory ends the program. The 500 for
  a decoded value or a coroutine's frame that did not fit, and the 413 for a body that did
  not, are gone, and `router_stats::no_room` with them. A route's `json_limit` and the
  server's `max_body` are what bounds a body. The usage guide says so.
- An events route's code is there once for each version of HTTP, where one event and a list
  of them had a function each: 4,528 bytes less in `hello_web` for x86-64.
  Usage guide unchanged: nothing that a handler calls changed.
- Changed behaviour: an event of an events route, and the stream's head, leave behind the
  other handlers that are ready (`io::write`), not each by itself. When one change wakes
  100 listeners on connections of their own, the server on Linux sends their events with 4
  system calls over HTTP/1.1, and 1 over HTTPS; it took 102 and 100. An event to one
  listener leaves in the same moment as before. `event_writer::flush()` is new: what was
  sent goes now, for a handler that computes for long afterwards. It returns true when the
  bytes are on the wire, over each version of HTTP.
- Fixed: `web::serve` refused to compile with a state object that only events routes take
  (`binds_state` said that no handler does).
- Changed behaviour, over HTTP/1.1: a `web::body_reader&` handler whose read is
  `canceled`, by the server's stop, answers itself; what it returns after that is sent.
Usage guide unchanged: none of its handlers reads a body in pieces.
- `page.hpp`: `web::page`, a page made from pieces of HTML with members of a struct in
  braces. Each value is escaped by the place where it stands, and where no text is safe it
  does not compile. New hazards: "A page (`page.hpp`) escapes for the browser, not for the
  page's scripts" and "A page has the response that it is written into to itself".
- `web::query` and `web::required_query`: a parameter that is sent twice answers 400, as
  `web::field` does; the first one was taken.
- `refusals.hpp`: a state object with `answer_refusal` writes the body of every refusal
  that no handler wrote, the router's, a result's, a filter's and an HTTP/1.1 server's
  own, so that an API says no in one form.
- Fixed: a table with a route that reads a JSON body outside of a `web::filter` group did
  not compile with Clang.
  Usage guide unchanged: it is as the guide says.
- An outcome can have a word, `web::status_of<409, "sold_out">` and
  `web::unauthorized<"Bearer", "expired">()`, which tells apart two outcomes of one status
  and is the answer's text.
- `body_reader` and `event_writer` say that they belong to one core (`for_one_core`), so
  `net::run_on_every_core` refuses to give one to all.
  Usage guide unchanged: a program does not write it.
- A router takes a state object that is const (`router<Table, const S>`), for handlers
  with a `const S&`, an `S` (a copy) and const member functions; one that could change it
  does not compile, and the message says so. `binds_state<Table, const S>` is that of `S`,
  or a copy's.
  Usage guide unchanged: its state objects are changed by their handlers.
- Filters: `web::group<"/me", web::filter<who_asks>, ...>` runs a function before each
  route of the group, gives what it returns to the handlers that ask for it, and answers
  with its refusal otherwise, which is a 4xx or 5xx: any other status that it returns is a
  500 whose failure names the filter. `web::field<"name">` binds a header field. A group's
  prefix may be empty. New hazards: "A filter is asked only once a route is found" and "A
  filter guards the routes in its group and no others".
- Fixed: a `web::result` without declared outcomes that was given `web::status{0}` (what a
  failed request to another server leaves behind) answered 200 with an empty value; it is
  a 500.
- `web::query` and `web::required_query` refuse a type whose `from_text` may throw, as a
  capture does.
- Fixed: a coroutine handler whose peer drops or half-closes is stopped even when its
  request has a body (whole or streamed), and a pipelined next request ends the watch
  without stopping the handler; chunked bodies count too. The README's peer-watch hazard
  now names the buffer-room bound.
  Usage guide unchanged: the guide does not state the watch's body rule.
- A 401 names its challenge at compile time: `web::unauthorized<"Bearer">()` returns
  `web::unauthorized_t<"Bearer">`, and its response carries `WWW-Authenticate`. The bare
  `web::unauthorized()` and `web::status_of<401>` forms are gone; a response with no room
  for the field is a 500 with its reason instead, and a runtime 401 with no declared
  challenge (`web::status{401}` or a wildcard result holding it) is answered 500 Internal
  Server Error (RFC 9110 15.5.2). Every standard status the framework answers has its
  standard reason phrase on the status line and as a body (`http::reason_phrase` and
  `respond.cpp`).
- Changed: a handler gets a request body only through a body parameter: a described type,
  the new `web::body_bytes` (the whole body in the request's arena) or the new
  `web::body_reader&` (a coroutine handler reads pieces as they arrive, so a body larger
  than memory stays streamed). A table with either is a pulling handler, and its
  whole-body routes' bodies are pulled before binding; a route binding
  `const http::request&` sees an empty body in every table, whatever other routes are
  beside it. A route without a body parameter reads no body. `web::json_limit<N>` applies
  only to a route binding the whole body (`web::body_bytes` or a described type).
- Usage guide unchanged: the guide's routes read no request body.
- `fetch_hook::connect_waiting`: a reported get is its connect's watch where the connector
  has `connect_watched` (`dns::connector` over netstack's streams), and the hook hears the
  wait for the SYN-ACK with its retransmission deadline (decision 0244 amendment A4). A
  fetcher with `no_fetch_hook` is unchanged.
Usage guide unchanged: the guide's fetch reports nothing.
- With `VTR_ASYNC_FRAMES` (coro's full tier, decision 0107 items 4 and 5) a handler's task
  enters the running frame when it starts and leaves it when it ends, as coro's tasks do;
  the error page shows the server's coroutines under a handler that is no coroutine, and a
  waiting coroutine of the application's "waiting at" the place of its await, with that
  line's text, where it said "which begins at". The plain text marks such a frame
  "(awaited)" on its first line, which `tools/symbolize` reads, before the source line.
- Usage guide unchanged: it shows no awaited coroutine's line.
- `fetch` knows `dns::connect_status::local_name`, and answers it as a name that was not
  found, as before.
- Usage guide unchanged: a page that fetches gets the same answer for such a name.
- Changed: a reported get (a fetcher with a `fetch_hook`) gives its connect its own
  operation as a `web::cause`, when the connector takes one (`dns::connector`'s context,
  which goes to its lookups), so a host's log draws the get's lookups under it. A get
  that reports nothing, and a connector that takes no context, connect as before.
- Usage guide unchanged: a get is called as before; only a host's log reads the cause.
- Fixed: in a table with a body route, a handler's `web::cause` was 0, the router's pull
  running after the host's source had been reset. The router now takes the cause the
  source holds at its call and binds it in both of the pull's dispatches.
- Usage guide unchanged: a handler takes a `web::cause` as before; it now gets it in a
  table with a body route too.
- `vtr/web/testing/table_steps.hpp`, for tests: `steps_of_routes<Routes>()` gives for each
  route what the router reads of a path before it is that route's.
- Usage guide unchanged: the header is for tests of the router and pictures of it.
- Changed: a request's route is found another way (decision 0259). The path is no longer
  split into segments that are compared one after another: a switch on its length, and on
  one byte where routes share a length, leaves one route, whose text is compared once,
  whole; routes with captures follow in sections. The precedence, captures, refusals and
  compile errors are as before. A route is found in about a third of the instructions; a
  path with an escape is walked twice. A small table pays for it in code: an image with two
  routes, one of them with a capture (`hello_minimal`), is about 1 KB larger, one with
  hello-web's 18 routes a little smaller.
- Clang compiles a table of 200 routes at its default limit of constant-evaluation steps.
- Usage guide unchanged: nothing that an application writes or sees has changed.
- Changed: the default error page is laid out for a reader. It says first what was thrown
  and what that was thrown while handling (no longer "caused by"), then the calls that led
  to each, the application's shaded and the platform's folded, light or dark as the
  reader's system is; at the end all of it as text with addresses, which
  `tools/symbolize/symbolize.py` reads from a saved or copied page. What a client that
  asks for text gets has the same words.
- The error page shows an application's call with its file and line and the source line,
  from two optional members of a `symbol_source`, `place_at` and `source_at`.
- A function of the application's that the compiler inlined, a handler or what it calls,
  is a call of its own on the page, with its name, place and source line, from a third
  optional member, `inlined_at`. A router whose page has symbols calls each handler from a
  function that is that handler's alone: side by side in the router, two handlers' throws
  can become one, which is neither's. No other router changes.
- `basic_error_page` has two fields, `shown` and `source_lines`, both on by default, which
  a program may set at any time on the server's executor.
  `basic_error_page_without_source` is the same page in a program that is to hold none of
  its source.
- The usage guide, `USAGE.md`, and its examples: `web_first` (a house's lamps read,
  switched and followed by an events route over io_uring) and `web_lamps_test` (the same
  table asked through `web::testing::ask`). The README's per-test evidence moved to
  `tests/README.md`.
- `vtr/web/style.hpp`: `style`, a static style sheet as a handler result (text/css, as
  `script`), for a theme's sheet made at compile time (hello-web's `/theme.css`).
- Changed: `basic_fetcher` takes its hook as a third parameter, `no_fetch_hook` by default:
  such a fetcher holds no hook and tests none in a get. `report_to` is for
  `basic_fetcher<C, T, fetch_hook>`, the type the hosts' `web::fetcher` names.
- Usage guide unchanged: web has no usage guide yet (phase 12l).
- A handler may take a `web::cause` (`vtr/web/cause.hpp`, decision 0244): the event log's
  operation its request is, from a `web::cause_source` state the host binds when some
  route takes one (`binds_cause`), else id 0. `basic_fetcher::get` takes one as its last
  parameter, defaulted to none, and reports each get to a `fetch_hook` (`report_to`):
  its start with that cause, the connection, and its end, once, also after a throw or the
  frame's destruction. Unset, a get pays one test of the hook. A caller of `get` is
  unchanged.
- Usage guide unchanged: web has no usage guide yet (phase 12l).

- An events route's handler may name `const http::request_head&` after its writer, beside
  its state objects: the router passes the request's head (a reconnecting client's
  Last-Event-ID, for one). `web::log_stream` uses it: each line's event has the line's
  sequence number as its id, and a reconnecting client resumes after its Last-Event-ID (a
  "dropped" event for lines the ring lost, or with data "unknown" for an id the feed never
  wrote).

- The default error page goes on past the response buffer (http's further buffers): a page
  with causes arrives whole; with no buffer left for a piece it is replaced by its title
  and a line saying it was left out, never sent with pieces missing.
- `vtr/web/event_format.hpp` (decision 0117 item 4): the event stream's framing for
  server-sent events, `format_event` (`event:`, `id:`, a `data:` line per line of the
  data, the dispatching blank line), `format_comment` and `format_retry`; a name or id
  that would start a line is refused with `invalid_argument`.
- `vtr/web/events.hpp` (decision 0117 items 2, 3, 5 and 6): `web::events<Path, fn>`, a
  GET route streamed as `text/event-stream` through `event_writer` (`send`, `comment`,
  `retry`, `stop`); a router whose table holds one is `http`'s mixed handler
  (`streams`, `stream`). A table without one compiles as before.
- `event_writer::send(std::span<const server_event>)` (decision 0116 amendment A2): several
  events with one flush, so a burst holds one response buffer instead of one per event.

- `web::html` (`vtr/web/html.hpp`, decision 0116 item 2): static HTML text as a handler
  result, 200 with `Content-Type: text/html; charset=utf-8`, a 500 when it does not fit
  the response buffer. `web::script` (`vtr/web/script.hpp`, decision 0116 amendment A1):
  static JavaScript as a handler result, the same with `text/javascript`. The clock's
  stability is read through web-host's `web::host_view`, not the clock: the
  `wall_clock::service_hooks` entry and `wall_clock::stability` that held it are removed.

- `web::arena` is `alloc::arena` (decision 0114 item 4): a handler's `web::arena&` is the
  request's arena itself, and its marks rewind (the `arena_handle` it was, and the copy of
  it the router made in the arena for a coroutine handler, are gone). The binders,
  `router::grow`, `basic_fetcher::get`'s `into` and `write_allow` take `alloc::arena&`;
  a pulled body grows in place through `alloc::arena::extend`. The hazard "`web::arena&`'s
  marks rewind nothing" is closed; new hazard: `web::arena&` is the request's arena, which
  a handler must not release, reset or adopt from.
- Requests' arenas are `alloc::arena`s (decision 0114). A coroutine handler that binds
  the request has its frame and the router's arena handle in an arena apart over the
  request arena's memory (`detail::frame_arena`, which holds itself in its first page and
  gives its pages back when the frame ends), so `take_arena(into)` never takes the frame.
  The router marks and rewinds the request's `alloc::arena` itself. New hazard:
  `web::arena&`'s marks rewind nothing.
- A router's prepared heads list its handlers' statuses first, so the common answer (a
  200) is found first. The matcher's and binder's fold lambdas are inlined where called
  (Clang built a closure per request for an outlined one). With the two entries below,
  `web_bench`'s router takes 1.035 (Clang 20) and 1.026 (GCC 14) of a hand-written
  dispatcher's instructions with the same duties, from 1.07 and 1.08.
- The router compares field names, a Content-Type's media type and a Host against its
  constants a word at a time (the constant's words and letter mask built while
  compiling), not a byte at a time lowering both sides.
- `match_accepts`: an Accept value rates several media types in one pass, each element
  parsed once. The router rates a negotiated group's types with it once per request
  (it parsed the value again for each candidate route), and the error page its two
  types; `match_accept` is its one-type case. tchar is a table lookup.
- The default error page names an exception's causes (decision 0107 item 8): each level
  of a `std::throw_with_nested` nest, up to three, under "caused by" with its own trace;
  the outer frames a cause shares with the trace above are one line. The legend is
  printed once, after the last trace.
- The status page's source table has each source's poll and the kisses it sent, so a
  source a RATE kiss slowed shows its longer poll.
- A reading's offset after a step is what the step left, not the step (decision 0108
  amendment A5): after a step from no time it was years. `clock_system`: the system's
  variables as the clock reports them, which the text page and the JSON form share.
- A response an `accepts` route gives, and the 406 when no route's type is acceptable,
  carry `Vary: Accept` (RFC 9110 12.5.5); a table without an `accepts` predicate has none
  of it. `format_server`: a source's server as the status page writes it, for the JSON
  form too.
- `web::json_limit<N>` (decision 0108 item 5): a body limit per route, given after the
  handler as a predicate is; past it 413, a declared length refused before a byte is read.
  Two on one route, or one on a route that binds no body, do not compile. A table without
  one has none of its code.
- `wall_clock::now()` gives the RTC's time from a seed, and every reading carries its
  quality (`time_quality`: `rtc`, `synchronized`, `past_holdover`); past the holdover the
  time is still given (decision 0108 amendment A4). `unix_time()` (Date) only from NTP's
  time. `format_time` writes the quality after the time, and `/ntp`'s "synchronized" line
  says "no, past holdover" past it.
- The error page tells the application's frames from the platform's (decision 0107 item
  10a): a `symbol_source` may have `origin_at(pc)` (`web::frame_origin`); when it classes
  the trace, the page stars the application's frames (shaded in HTML), mutes the
  platform's and prints a legend; a source that cannot class marks nothing.
- `web::created(value, location)` checks its location: one holding a byte no URI-reference
  holds (RFC 3986 2), or a response with no room for the field, is a 500 with its reason
  (the body and a body type's content type dropped) rather than a 201 without Location.
- Compile-failure tests for a coroutine handler's rules (`web_coro_refused_0` to `_3`).
- `web_accept_fuzz`: negotiation through the router against a reference negotiator
  (`fuzz/accept_reference.hpp`, tested by `web_accept_reference_test`).

- `Allow` (a 405's and `OPTIONS *`'s) is a constant per trie leaf's method set, built at
  compile time (`detail/allow.hpp`); only a 405 whose path reached leaves of different
  sets builds their union in the request's arena, and only a table where one path can
  reach two leaves has that code. `OPTIONS *` no longer answers 500 for a full arena.

- Prepared heads (decisions 0028 and 0048): the statuses a table answers with a text body
  or none have their status line and `Content-Type` prepared at compile time
  (`http::prepared_head` of `detail::text_head`), used by the router's results and
  refusals; `router::prepared_heads` lists them for `http2`'s server, which sends their
  HPACK images.

- A router with a body route is a pulling handler (`http::pulling_handler`): the server
  calls it after the head, and it pulls the chosen body route's body through
  `request::streamed_body()` into the request's arena before binding (413 when the arena
  cannot hold it; a failed body left to the server). The trait adapters specialize is
  renamed `web::body_reader` to `web::body_parameter`, so it is not confused with the
  servers' `body_reader` class.
- The default error page prints the record's awaited frames after its machine frames
  (decision 0107 items 1 to 3): each coroutine the exception left, numbered on from the
  machine frames, named by the page's symbols without its clone suffix and marked
  `(awaited)`. `handler_task`'s promise derives from `vtr::async_frame`.
- A `symbol_source` may describe its image (`image(out)`): the default error page then
  prints an `image:` line before the trace (decision 0107 item 10), which
  `tools/symbolize/symbolize.py` reads.
- An integer capture or query parameter converts through `charconv::to_integer`, the
  fetcher's Host port and the status page's integers are written with
  `charconv::format_integer`: `web` depends on `charconv`. A character type is no longer
  an integer capture.
- `time_status_page` and the arena form of `format_time` throw `vtr::out_of_space` when
  the request's arena has no room (a 500), not an empty page; the status page's
  "synchronized" line is the clock's (what `/now` answers), with the clock's stratum and
  leap until the discipline's first update.

- A handler takes the version-neutral `http::request` and `http::response`: one naming a
  version's own type (`http2::response&`, a type derived from either) is a compile error
  saying so (decision 0108 item 13).
- A table with coroutine routes is served by `http2`'s server too, which now awaits
  http's awaited kind (`web_h2_test`).
- `wall_clock::seed`: the clock starts at a host's RTC time (from the leap table's last
  change to 2^31 s after it), still without a time until the first adjustment.
- Time from NTP (decision 0108 items 10 and 11): the Date-source concept is renamed
  `web::date_source` (it was `web::wall_clock`) and may return `std::optional`, no Date
  being sent while it is empty; `web::wall_clock` is now the class a handler takes for the
  NTP-disciplined time and the service's status; `web::unavailable(seconds)` answers 503
  with Retry-After. The library depends on `ntp` and `timebase` (headers only until
  `wall_clock` is used).

- Error handlers (decision 0105): a state object satisfying `web::error_handler` answers a
  handler's failure through http's `failure_response`; `basic_error_page<Symbols>` is the
  standard 500 page with the exception and the trace of its throw (throw-trace, any
  exception thrown), HTML or text by Accept, escaped. Opt-in; a table without one links
  none of it, and a program that passes it links throw-trace's capture.

- First version: the routing core (decision 0101). Route tables are types (routes,
  nested groups, controllers; function, member-function and captureless-lambda
  handlers), dispatched by node functions generated from a trie built by constant
  evaluation. Literals take precedence over captures, captures are typed by their
  handler's parameters, a trailing catch-all binds the rest of the path, and routes that
  differ only by `accepts` are negotiated per RFC 9110 12.5.1; every other overlap is a
  compile error naming both routes. Predicates on header, Content-Type, Accept, host and
  query, read in one pass. Bindings of state, the request's arena, the request and
  response, captures and query parameters, decoded once through `uri` into the arena;
  results as text, statuses and `result<T, Errors...>`. Refusals 400, 404, 405 with
  `Allow`, 406, 415 and 500 are values; HEAD runs GET routes. Tested per behaviour and
  per refused table, fuzzed by `web_match_fuzz`, benchmarked against a hand-written
  dispatcher by `web_bench`.
- Coroutine handlers (decision 0102): `handler_task<T>`, without the elision attribute,
  its frame from the request's arena (500 when it does not fit); a table with a
  coroutine route makes the router `http`'s awaited kind, returning an
  `awaited_response`. Captures and queries bind by value for them; `io::cancel_token`
  binds the connection's stop. Tests: `web_coro_test`, `web_serve_test`.
- After the adversarial review of `web`: a coroutine handler that takes the arena no
  longer frees its own frame (decision 0102 item 7: the router keeps the arena until the
  frame is destroyed; `web_arena_test` under ASan); its stop token is also requested
  when the peer drops (item 8, `http`'s peer watch); a catch-all that begins with '/' or
  holds "//", and a catch-all or text capture holding '\' (raw or "%5C"), are 400
  (decision 0100 item 14); a fetch is `timed_out` only by its own client's deadline,
  `invalid_request` for a target the client refuses or an invalid config, and
  `no_resources` for an empty pool. The fuzz table gains an `accepts` group, a HEAD
  route, a predicate and a `from_text` capture, with seeds for each refusal.
- What binds changed (decision 0100 item 10): a catch-all with a "." or ".." segment
  (raw or from "%2E") is 400, as is a text capture that is "." or "..", or decodes to
  hold '/'; a text capture, a catch-all and a text query value that decode to hold a
  control byte (0x00 to 0x1F, 0x7F) are refused (400; an optional query takes its
  default). A `from_text` type declaring `any_bytes` (`web::takes_any_bytes`) opts out.
  A literal no longer matches an escape of a reserved character ("/v%3B1" is not
  "/v;1"; RFC 3986 2.2, 6.2.2.2): only escapes of unreserved characters match.
  `router.hpp` states what it relies on in an origin-form target.
- `basic_fetcher` (`vtr/web/fetch.hpp`): a GET by name for a coroutine handler over
  `dns::connector` and a fresh `http::client`, its outcomes `fetch_status` values, the
  caller's stop closing the connection; web now depends on `dns`. `binds_state<Table, T>`
  says whether a table's handlers take a `T`. Integer captures convert without
  `<charconv>` (`detail::parse_integer`), so web builds freestanding. Tests:
  `web_fetch_test`, `web_bind_test`.
- A method no route names and no standard defines is 501 (RFC 9110 15.6.2;
  `router_stats::not_implemented`), where it was 405 or 404; `OPTIONS *` is 200 with
  `Allow` listing the table's methods and no content (RFC 9110 9.3.7;
  `router_stats::server_options`), where it was 400. A state object that is a
  `web::wall_clock` gives the router `unix_time()`, so the server sends Date. An
  absolute-form target is split by `uri::split_absolute_target`, not `uri::parse_target`:
  it refuses what `parse_target` refuses, and an image that routes holds none of `uri`'s
  `parse` or `parse_authority`. Tests: `web_test`, `web_serve_test`.
