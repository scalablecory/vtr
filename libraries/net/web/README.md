# web

Status: experimental (0.1.0). Decision 0101.

Names: target `vtr::web`, include `<vtr/web/...>`, namespace `vtr::web`.

A typed router over `http`'s plain handler: the route table is a type, matched by code
generated at compile time from a trie of its patterns, and each route's captures, query
parameters, state and request are bound to its handler's parameters. Overlapping routes
are compile errors; refusals (400, 404, 405 with `Allow`, 406, 415, 501) are values. It is
freestanding, allocates only from the request's arena, and does no I/O of its own: `http`
serves it, and a coroutine handler awaits what the application's state gives it. The
hosts that run an application file as a Linux process, a UEFI image or a twin
(`web::run`) are compositions in `platforms/web-host/`, not here.

- Tables of `get`, `post`, `put`, `patch`, `delete_`, `head`, `options` routes, nested in
  groups and controllers; handlers are functions, member functions or captureless
  lambdas.
- Patterns of literals, typed captures (`{id}`, typed by the handler's parameter) and a
  trailing catch-all (`{path...}`); literals take precedence over captures.
- Predicates: `header`, `content_type`, `accepts` (negotiated per RFC 9110 12.5.1, its
  answers and its 406 with `Vary: Accept`, 12.5.5), `host`, `query_is`; their fields read
  once, none read when no route has one.
- Bindings: state objects by type, `web::arena`, the request and the response, the
  connection's stop (`io::cancel_token`), captures, `web::query` with a default and
  `web::required_query`.
- Coroutine handlers: a handler returning `web::handler_task<T>` awaits I/O before it
  answers; its frame lives in the request's arena (500 when it does not fit), and the
  response is buffered until it finishes. The router is then `http`'s awaited handler
  kind.
- Results: text, `web::status`, the named statuses, `web::unavailable(seconds)` (503 with
  Retry-After), `web::created(value, location)` (201 with a body and a run-time Location
  after the prepared head; 500 for a location with a byte no URI holds), and
  `web::result<T, Errors...>` whose declared outcomes are the only ones it can hold.
- Adapter points for body types (`body_parameter`, `body_writer`): `web-json`'s
  `<vtr/web/json.hpp>` makes JSON-described types parameters read from the body and
  results; a program without an adapter has none of it. A table with a body route makes
  the router a pulling handler (`http::pulling_handler`): the server calls it after the
  head, and the chosen body route's body is pulled into the request's arena (413 when it
  does not fit) before its parameters bind; no other route reads the body.
- A body limit per route (`web::json_limit<N>`, decision 0108 item 5): past it 413 (RFC
  9110 15.5.14), a declared length refused before a byte is read, a body without one as
  soon as the bytes read pass N. The server's `max_body` still applies first, with its own
  413, so the route's limit is in effect the smaller one; a limit above `max_body` changes
  nothing and is not refused, since `max_body` is a run-time setting the table cannot
  see. What the router leaves unread is the server's: HTTP/1.1 reads and discards it (at
  most `max_body`) and keeps the connection, HTTP/2 resets the stream with NO_ERROR after
  the 413 (RFC 9113 8.1). A table without a `json_limit` has none of its code.
- Prepared heads (decisions 0028 and 0048): each status the table answers with a text
  body or none (its result types' statuses, its predicates' failures, its own refusals)
  has its status line and `Content-Type` prepared at compile time
  (`http::prepared_head`), which the response uses instead of the server's run-time
  head; `router::prepared_heads` lists them, so `http2`'s server sends each as its HPACK
  image. The server fills in what varies (`Server`, `Date`, `Content-Length`, added
  fields). A handler that binds the response, and a body type's own content type, get the
  run-time head.
- HEAD served by GET routes; `Allow` from the routes the path matched (a compile-time
  constant per leaf); 501 for a
  method no route names and no standard defines; `OPTIONS *` answered with the table's
  methods.
- A Date source among the state objects (`web::date_source`: seconds as `std::int64_t`,
  or a `std::optional` empty while the clock is not set) gives the server its `Date`
  field; a table without one has no clock code.
- `web::wall_clock`, the time of day a handler takes by reference: a clock the host's NTP
  service (`web::ntp`, platforms/web-host) disciplines over the host's raw clock. Each
  reading carries its quality (`time_quality`): the RTC's time from a seed (`seed`, a host
  with one), NTP's from the first adjustment, and NTP's past the holdover; empty with
  neither a seed nor an adjustment, and the Date source only once NTP set it (decision
  0108 amendment A4). With the service's state as values (`time_status`: ntp's system and
  per-source snapshots, the pool's replacements) for a status page (decision 0108 items 10
  to 12, amendment A2). It is a `date_source`. Its text forms: the time to the millisecond
  (`format_time`) and a status page like chrony's `tracking` and `sources`
  (`time_status_page`, a handler), each server as `format_server` writes it; the JSON
  forms are `web-json`'s `vtr/web/time_json.hpp`.
- Error handlers (decision 0105): a state object that is a `web::error_handler` answers a
  handler's failure in place of the bare 500; the default, `basic_error_page`, is the
  standard 500 page (HTML or text by Accept, escaped) with the exception and the stack
  trace of its throw (throw-trace), then the coroutines that awaited the one it left,
  innermost first, each marked `(awaited)` (decision 0107 items 1 to 3); with symbols that
  class frames (an image's), the application's frames starred and shaded and the
  platform's muted, under a legend (item 10a); then each cause of a
  `std::throw_with_nested` nest, up to three, under "caused by" with its own trace, the
  outer frames it shares with the trace above said in one line (item 8). Opt-in: without
  one nothing of it is linked; a program that passes one links throw-trace's capture
  (`vtr_app(... TRACES)`), or fails to link.
- Fetching from another web server by name, for a coroutine handler: resolve, connect,
  one request on a fresh `http` client, the status, Date field and body in the arena, and
  every way it ends a `fetch_status` value.

API: `vtr/web/routes.hpp` (`route`, `routes`, `group`, `get`, ..., `route_count`),
`vtr/web/router.hpp` (`router`, `router_stats`, `route_name`, `binds_state`,
`date_source`, `binds_cause`), `vtr/web/cause.hpp` (`cause`, `cause_source`),
`vtr/web/wall_clock.hpp` (`wall_clock`, `wall_time`, `time_status`,
`time_source`, `replaced_time_source`), `vtr/web/time_page.hpp` (`format_time`,
`format_server`, `clock_system`, `format_status`, `time_status_page`), `vtr/web/fetch.hpp`
(`basic_fetcher`, `fetched`, `fetch_status`, `fetch_config`, `fetch_hook`, `no_fetch_hook`,
`fetch_trace`, `fetch_step`), `vtr/web/bind.hpp` (`arena`,
`query`, `required_query`, `from_text`, `takes_any_bytes`), `vtr/web/predicates.hpp`,
`vtr/web/results.hpp` (`status`, `status_of`, `result`, `not_found`, ...),
`vtr/web/negotiate.hpp` (`match_accept`, `match_accepts`, `accept_weight`,
`media_type_of`), `vtr/web/handler_task.hpp` (`handler_task`, `awaited_response`),
`vtr/web/errors.hpp` (`error_handler`, `basic_error_page`, `symbol_source`,
`frame_origin`, `no_symbols`).

```cpp
web::result<todo_view, web::not_found_t> find(store& db, std::uint32_t id);
struct api : web::routes<web::get<"/", hello>,
                         web::get<"/todos", list>, // list(store&, web::query<"limit", unsigned, 10>)
                         web::get<"/todos/{id}", find>,
                         web::post<"/todos", add, web::content_type<"application/json">>,
                         web::get<"/ping", [] { return "pong\n"; }>> {};
web::router<api, store> app(db); // an http::handler: http::serve(..., app, ...)
```

An events route (`<vtr/web/events.hpp>`, decision 0117) streams server-sent events: its
handler takes a `web::event_writer&` and the state objects it names (or
`const http::request_head&`, the request's head, for a field such as Last-Event-ID), and
the router becomes `http`'s mixed handler, streaming only the GET and HEAD requests to
that path (chunked on HTTP/1.1, DATA frames on HTTP/2). Each `send` is awaited until it is
sent (back-pressure), and `stop()` fires when the client goes or the server stops:

```cpp
vtr::task<void> ticks(web::event_writer& events, clock_app& app) {
  while (co_await events.send({.data = "tick"}))
    (void)co_await app.ex->sleep_for(seconds(1), events.stop());
}
using api = web::routes<web::get<"/", hello>, web::events<"/ticks", ticks>>;
```

A coroutine handler (decision 0102) takes `web::arena&` or `const http::request&`, whose
arena holds its frame, and its captures and queries by value:

```cpp
web::handler_task<web::result<std::string_view, web::status_of<502>>>
now(clock_app& app, web::arena& arena, vtr::io::cancel_token stop) {
  auto time = co_await app.upstream.fetch("/time", arena, stop); // the app's own I/O
  if (!time)
    co_return web::status_of<502>{};
  co_return *time; // text in the arena: it outlives the frame's locals
}
struct clock_api : web::routes<web::get<"/now", now>, web::get<"/ping", ping>> {};
```

`web::basic_fetcher<Connector, Timers>::get(host, port, target, arena, stop)` is the
upstream such a handler awaits: `Connector` is `dns::connector` over a host's resolver and
TCP, so a fetch fails with `name_not_found`, `resolver_timeout`, `resolver_failure`,
`connect_failed`, `bad_response`, `too_large`, `timed_out`, `no_resources`, `canceled` or
`invalid_request` (a target the client refuses, or a config that is not valid), each a
value the handler maps to its status (`examples/hello-web/hello.cpp`: 504 for the
timeouts, 502 for the rest). A get is `timed_out` only when its own client's deadline
passed, whatever other gets of the fetcher do meanwhile. A host names the type
`web::fetcher` and binds it as state only when `web::binds_state<Table, web::fetcher>`;
with `web::ipv6` a handler names `web::fetcher6` instead (`platforms/web-host/README.md`).
`basic_fetcher`'s third parameter is its hook: `no_fetch_hook` (the default) holds and tests
nothing; `fetch_hook`, which the hosts' `web::fetcher` takes, reports each get to the
host's event log.

Example: `examples/web_example.cpp` (a REST table with a query parameter, a result
type, a controller and a lambda, driven with requests as the server would give them).

Standards: RFC 9110 (HTTP semantics: 9.3.2 HEAD, 9.3.7 OPTIONS, 12.5.1 Accept, 15.5.6
405 and 10.2.1 Allow, 15.6.2 501, 6.6.1 Date); RFC 9112 3.2 (request-target forms); RFC
3986 (path segments and their percent-encoding, through `uri`).

Untrusted input: request targets, methods and fields from HTTP clients; fuzzed by
`web_match_fuzz` and `web_accept_fuzz`.
Footprint gate: `web_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc8259.md`, `rfc9110.md`.

## Files
- `include/vtr/web/routes.hpp`: `route` and its method aliases, `group`, `routes`,
  `route_count`.
- `include/vtr/web/router.hpp`: `router`, `router_stats`, `route_name`, `binds_state`,
  `date_source`; the request's path from the target, the refusals, `OPTIONS *`.
- `include/vtr/web/wall_clock.hpp`: `wall_clock`, `wall_time`, `time_quality`,
  `time_status` and its source rows.
- `include/vtr/web/time_page.hpp`: `format_time`, `format_server`, `clock_system` (the
  system as the clock reports it, for the text and JSON forms), `format_status`,
  `time_status_page` (the NTP clock as text).
- `src/time_page.cpp`: the text writer (fixed point by integer arithmetic), the civil
  date, the page's sections.
- `src/wall_clock.cpp`: `wall_clock`'s bodies (the raw clock's epoch and its seed,
  adjustments, holdover, Unix time).
- `include/vtr/web/fetch.hpp`: `basic_fetcher`, a GET by name over a connector and a
  fresh `http::client`; `fetch_hook`, where a host's event log hears each get start,
  connect and end, under the cause it was given.
- `include/vtr/web/cause.hpp`: `cause`, the event log's operation a handler's work is
  done for, and `cause_source`, the state a host binds to give it (decision 0244).
- `include/vtr/web/bind.hpp`: `arena`, the `from_text` concept, `query`,
  `required_query`.
- `include/vtr/web/predicates.hpp`: `header`, `content_type`, `accepts`, `host`,
  `query_is`; the route option `json_limit`.
- `include/vtr/web/results.hpp`: `status`, `status_of`, the named statuses,
  `unavailable`, `result`.
- `include/vtr/web/html.hpp`: `html`, static HTML text as a handler result (text/html; a
  page with no buffer left for it is a 500; decision 0116 item 2).
- `include/vtr/web/script.hpp`: `script`, static JavaScript as a handler result
  (text/javascript, as `html`; decision 0116 amendment A1).
- `include/vtr/web/style.hpp`: `style`, a static style sheet as a handler result (text/css,
  as `script`).
- `include/vtr/web/event_format.hpp`: `server_event`, `format_event`, `format_comment`,
  `format_retry`: the event stream's lines for server-sent events (decision 0117 item 4).
- `include/vtr/web/events.hpp`: `events` (a GET route streamed as server-sent events) and
  `event_writer` (`send`, one event or several with one flush; `comment`, `retry`,
  `stop`), decision 0117 items 2, 3, 5 and 6, and decision 0116 amendment A2.
- `include/vtr/web/negotiate.hpp`: Accept ranges and weights, media types.
- `include/vtr/web/handler_task.hpp`: `handler_task`, its promise (the frame from the
  request's arena), `awaited_response`.
- `include/vtr/web/detail/pattern.hpp`: `fixed_string`, the pattern parser, capture
  kinds and their syntax, the limits.
- `include/vtr/web/detail/handler.hpp`: a handler's parameters and the capture kinds
  they give.
- `include/vtr/web/detail/table.hpp`: flattening a table, the conflict rules and their
  diagnostics, the trie built by constant evaluation.
- `include/vtr/web/detail/match.hpp`: the generated matcher: node functions, method,
  predicates, negotiation.
- `include/vtr/web/detail/invoke.hpp`: binding a chosen route's parameters, then calling
  its handler and writing its result, or building a coroutine handler's task.
- `include/vtr/web/detail/respond.hpp`: status bodies, text, `Allow`, the standard
  methods.
- `include/vtr/web/detail/allow.hpp`: the `Allow` values of a table's leaves and of every
  method, built at compile time, and whether a path may reach two leaves.
- `include/vtr/web/detail/heads.hpp`: the prepared heads: `text_head`, the statuses a
  result type names, a router's table of heads.
- `src/negotiate.cpp`: Accept parsing and media-type comparison.
- `src/respond.cpp`: status reasons, the response writers, `Allow`, the standard methods.
- `include/vtr/web/errors.hpp`: `error_handler`, `symbol_source`, `frame_origin`,
  `no_symbols`, `basic_error_page`.
- `src/error_page.cpp`: the default error page (HTML or text, escaping, the `image:` line
  when the symbols describe their image, the trace and its awaited frames, each frame's
  class when the symbols give one, the causes with the frames they share elided).

## Ownership, cancellation, allocation

A router holds a reference to each state object given to its constructor; they must
outlive it. Matching borrows from the request: captures, query values and predicate fields
are views into the request's head until bound. A capture or query value without an escape
is bound as a view into the request; one with an escape is decoded into the request's
arena (`uri::decode`), once, after its route is chosen. The `Allow` field of a 405 and of
`OPTIONS *` is a constant built at compile time, one per trie leaf's method set
(`detail/allow.hpp`); only a 405 whose path reached leaves of different sets (a table
where matching falls through, a literal's refusal tried again as a capture) builds their
union in the same arena. Every such view lives as long as the request; a handler that
keeps one copies it. The router allocates nothing else, holds no buffer, and has no
coroutine of its own.

A coroutine handler's frame is allocated from the request's arena after its parameters are
bound (a `web::arena&` parameter is the request's `alloc::arena` itself, decision 0114
item 4: nothing is made for it); the arena frees the frame when the request ends, after
the server's await. Its captures and queries are copied into the frame (taking them by
reference is a compile error); state objects, the request and the response are referenced
and outlive it. The `awaited_response` the router returns owns the frame: the server
awaits it once, and destroying it (a connection torn down while the handler waits)
destroys the frame, the handler's locals with it, abandoning what it awaited as a
`vtr::task` does. Text a handler returns must outlive its frame (state, the request or the
arena). A handler that binds the request may take its arena (`take_arena(into)`, into an
`alloc::arena` of its own over the same memory): its frame is then in an arena apart
(`detail::frame_arena`, decision 0102 item 7), over the request arena's memory, which
holds the frame (even when the handler also binds `web::arena&`) and gives its pages back
when the frame ends, so what the handler takes never holds its own frame and taking it
never frees the frame. Cancellation: the `io::cancel_token` parameter
(`http::request::stop()`) is the server's stop joined with the peer's drop: while a
coroutine handler's request without a body waits, `http` reads the connection for the
peer's end of stream or reset (decision 0102 item 8), so what the handler awaits ends then
rather than at its own deadline.

A fetcher refers to its connector, timers and buffer pool, which outlive it. Each `get`
takes two buffers from that pool (the client's request and response) and gives them back
when it ends; it copies the Date field and the body into the caller's arena (the body up
to `fetch_config::max_body`, reserved at once) and owns the connection, closed at the end.
The caller's stop closes the connection through a cancel registration, so a pending read
or write ends at once and the get ends `canceled`.

### Errors

`router::operator()` throws nothing of its own and has no `try`: a refusal is a value,
written as the response (decision 0096 item 4: a client chooses how often it sends a bad
request), and counted in `router_stats`. What a handler throws passes through unchanged,
the response as the handler left it; `http`'s handler boundary catches it and calls
`router::on_failure(head, thrown)`, which counts it and records the route that was running
(`last_failure`). A binding that fails (400 for a bad escape, an overflow, a required
query, or decoded text "Known hazards" lists as refused; 500 when the arena cannot hold a
decoded value) rewinds the arena to its mark before the route's bindings, giving back the
pages and runs the decoding took. A coroutine handler whose frame (or arena apart) the
arena's memory refuses is not run: 500, a value, the arena rewound likewise. What a
coroutine handler lets escape is kept in its promise until the server's await rethrows it
(with no suspension between), after the router records its route, so `on_failure` names it
though other requests ran meanwhile; the server answers 500 before the head. A router
whose state holds an error handler (`errors.hpp`, decision 0105) has `failure_response`,
which `http` calls after `on_failure` with the response emptied: the handler writes the
500 (`web::error_page`, the default, shows the exception and the trace of its throw; an
application's own may log or answer JSON). It is opt-in: without one the 500 is bare and
nothing of the exception reaches the client. A body goes on past the response buffer into
further buffers (`http::response::write`); one with no buffer left for it (out of memory)
is 500, and the default error page then says it was left out. `time_status_page` and the
arena form of `format_time` throw `vtr::out_of_space` (`errc::no_space`) when the
request's arena has no room for their text (the host's handler room too small: a 500, not
an empty 200). `basic_fetcher::get` throws nothing of its own: every failure of the
lookup, connection or response is a `fetch_status` (item 4.1, an outcome the handler
branches on); it passes through what its connector throws. There is no conversion boundary
in this component.

## Limits and frames

- Per pattern: `detail::max_segments` segments; per route: `detail::max_predicates`
  predicates; per table: `detail::max_routes` routes and 32 distinct methods. Each is a
  compile error when exceeded.
- The trie and the route information are constant data; a router object holds its state
  references and its counters (`router_stats`, the last route).
- An events route: the router's `stream()` frame and the route handler's frame per
  stream, and one frame per `event_writer` send while it is awaited, each from
  `vtr::task`'s allocation (`vtr/coro/frame.hpp`); the server holds at most one response
  buffer for the stream.
- Per request, on the stack: one view per trie level, the fields and query parameters the
  predicates read, and a few words of bookkeeping.
- Coroutine frames: one per coroutine handler call, in the request's arena (when the
  handler binds the request, in an arena apart over the same memory, with the
  `frame_arena` itself), none of the router's own; a
  frame larger than a page is a run of its own size. The connection's frames do not grow
  with the handlers: `web_serve_test` measures the same frames with a handler holding 4 KB
  as with one holding nothing (GCC 14 `-Og`: 12 frames, 5,224 B in all, the largest 1,032
  B; Clang 20 `-O2`: 1 frame of 6,656 B, every connection coroutine elided into it), the 4
  KB in the arena. A `vtr::task` a handler awaits at once is elided into the handler's
  frame under Clang and comes from coro's default pool under GCC.
- A fetch: the connector's and the client's coroutines, awaited from the handler (elided
  into its frame under Clang: `platforms/web-host/README.md`); two pool buffers; the body's
  `max_body` bytes in the arena (default 4096).
- Compile time grows with the table: 11 to 14 s for 200 routes ("Benchmarks").

## Known hazards

- A table named by an alias (`using api = web::routes<...>`) puts every route in every
  generated function's name: at 200 routes GCC takes almost five times as long and the
  symbols run to kilobytes. Name it as a struct derived from the table
  (`struct api : web::routes<...> {};`).
- A header predicate compares the field's first value only; a client that repeats the
  field is judged by its first.
- Decoded text (decision 0100 items 10 and 14, `bind.hpp`): a text capture, a catch-all
  and a text query value never hold a control byte (0x00 to 0x1F, 0x7F); a text capture
  never holds '/' and is never "." or ".."; no segment of a catch-all is "." or ".." (raw
  or from "%2E"), and none but the last is empty (no leading '/', no "//"); neither a text
  capture nor a catch-all holds '\' (raw or "%5C"). A capture or catch-all that would is
  400; a query value with a control byte does not convert (its '\' is data). Any other
  byte, non-ASCII included, reaches the handler as data. A `from_text` type with
  `any_bytes` (`web::takes_any_bytes`) opts out and sees them all. So a join onto a
  directory that splits on '/' or '\', or takes a leading separator for the root, stays
  inside it; a join that resolves other syntax (a drive letter "C:", a "~") does not.
- A coroutine handler's peer watch (`http`, decision 0102 item 8): a request with a body
  is not watched, so a peer that drops after sending one is seen only when the response
  is written; a client that half-closes after its request is taken for gone (its
  handler's stop requested; the answer still goes out); a pipelined request ends the
  watch. While the connection buffer is watched, `request::detach()` is refused.
- A coroutine handler that keeps the taken arena past its frame holds its pages until it
  releases it.
- `web::arena&` is the request's `alloc::arena` itself: a handler that calls its
  `release()`, `reset()` or `adopt()`, or rewinds to a position it did not take, frees the
  decoded parameters it was given (and a coroutine handler's frame, when it binds no
  request). Allocating, and rewinding to a mark the handler took, are safe.
- The router routes an origin-form target as its caller checked it (`router.hpp`): its
  bytes are visible ASCII, which `http` and `http2` check; the rest of RFC 9112's
  grammar is not checked again ('#' in a path is data).
- The wall clock (`router::unix_time`) is called on every response from the server's
  head formatting, which is `noexcept`: a clock that throws terminates.
- A literal matches an escaped segment only through escapes of unreserved characters
  ("/%7Eme" takes "/~me"; "/v%3B1" does not take "/v;1": RFC 3986 2.2, 6.2.2.2).

## Not supported

- A coroutine handler that streams its response: the response is buffered until it
  finishes. An events route (`web::events`) is the one streamed route kind.
- An events route with captures, predicates or a body: its path is literal, and a GET or
  HEAD takes it only spelled as written (an escaped spelling is answered 404).
- Capture type annotations in the pattern (`{id:u32}`): refused as an invalid capture
  name; the type is the handler's parameter.
- Group filters (before and after a group's handlers).
- JSON bodies and results in `web` itself: they are the `web-json` adapter's
  (`libraries/net/web-json`).
- Routes that overlap by design (a fallback beside a specific route): a compile error.
- A field predicate's comparisons other than exact (`header`) and media type
  (`content_type`).

## Verification

- `web_test`: matching, precedence and fall-through, capture syntax and conversion,
  escapes (borrowed, decoded, invalid, no room, reserved ones against a literal), the
  catch-all, dot segments, empty segments, '/', '\' and control bytes refused, 404, 405
  and `Allow` (a leaf's constant with a full arena, a union of leaves, which tables build
  one), HEAD, method case, 501 and a routed custom method, `OPTIONS *` and "*" otherwise,
  target forms, the Date source (an optional one too), `unavailable`'s 503 and
  Retry-After rounded up to a power of two (39 cases).
- `web_heads_test`: which responses use a prepared head (text, declared outcomes,
  `created`, a run-time status the table names, the refusals, `OPTIONS *`) and which do
  not (an unnamed status, a body type's content type, a handler binding the response);
  the heads `prepared_heads` lists, a handler's 200 first (8 cases).
- `web_wall_clock_test`: no time with neither a seed nor an adjustment, a step and a slew
  over the raw clock (a step's offset what it left, not the step), each quality and each
  change between them (the RTC's to NTP's by a step and by a slew, NTP's past the holdover
  and back), the service's hooks, the router's Date over it (none from the RTC's time), a
  seed and its refusals (9 cases).
- `web_time_page_test`: the time in RFC 3339 form (before 1970, leap days) with its
  quality, the status page's system lines, columns (a source's own poll and kisses
  among them), replacements and counters, every source and replacement at their widest
  within `time_page_max`, a page cut at a line, the handler in the arena, a full arena
  thrown as `out_of_space`, "synchronized" from the clock once a step set it, the RTC's
  time and past the holdover (11 cases).
- `web_created_test`: `web::created`'s 201 with Location (absolute, relative, escaped,
  every delimiter), none for an empty location, a 500 for each kind of byte no
  URI-reference holds (CR LF, space, control, raw non-ASCII, a cut or non-hex escape, '"',
  '<', '\') and for no room, a body type's 500 (5 cases);
- `web_event_format_test`: the event stream's lines (data split at LF, CR and CRLF, a
  name and an id, an empty id), a name or id that would start a line refused before a
  byte is written, a buffer one short, comments and `retry` (7 cases);
- `web_events_test`: events routes through `http`'s connection: the stream's head and
  lines, chunked; each send's await ending with no response buffer held; the table's other
  routes, 405 and 404 as before; a HEAD's head alone; the writer's stop at the client's
  half-close and reset; a send after the client went false; a name that would start a line
  refused before a byte, alone and in a batch; a route failing after its first event reset
  with the table's error handler not called (a route runs only once the head went out); a
  route naming the request's head given it, before or after its state; only a table with
  one a mixed handler (12 cases); over HTTP/2 in `web_h2_test`.
- `web_bind_test`: each binding, query defaults and refusals (control bytes included),
  `takes_any_bytes`, the arena's rewind (a rejected route's run given back before the
  request ends, a handler's own mark and rewind), results, response overflow, lambdas,
  controllers, nested groups, derived tables, a handler's throw and `on_failure`,
  integer conversion, `binds_state`, `binds_cause` and a `web::cause` from the router's
  `cause_source` or none (24 cases).
- `web_pull_test`: a body route makes the router a pulling handler; a body in pieces read
  whole into the arena (one block for a declared length, grown in place or copied when
  chunked; copied at every growth, under four times its size), 413 when the arena's memory
  refuses it, a failed body left to the server, a route without a body answered unread, a
  body route chosen by Accept saying Vary once though matched twice, and a `json_limit`: a
  declared length over it refused before a byte is read, a chunked body as soon as it
  passes it, a body given whole, exactly the limit taken (12 cases).
- `web_fetch_test`: a fetch by name on the simulator: the answer in the arena, the Host
  field, each connector outcome, not HTTP, a hang-up, too large, a silent upstream and
  its timeout decided per get, a stop, no arena room, a refused target, an empty pool, a
  `fetch_hook` hearing a get's start with its cause, its connection and its end once (and
  no step for one that never connects) (16 cases).
- `web_predicates_test`: each predicate and its refusal, priority over 405,
  negotiation, `Vary: Accept` on its answers and its 406 and on no other route, split
  Accept, a quoted-pair, a token's every tchar and no other byte, the word-at-a-time
  case-blind compare against every one-byte change of constants across word boundaries, an
  IP-literal host, no field loop without field predicates (20 cases).
- `web_coro_test`: coroutine handlers at the router: lazy start, the frame in the arena,
  plain routes and refusals ready at once, a memory refusing the frame or its arena apart
  (500) with the decoded values given back and what the arena held before the route kept,
  a frame larger than a page in a run of its own, bindings by value, a throw naming its
  route, a destroyed answer, the stop, a taken arena kept past the frame (13 cases).
- `web_arena_test`: a taken arena over heap blocks, given back at once, dropped or kept:
  the frame's arena is given back only after the frame, and a `web::arena&` bound beside
  the request stays usable after the take (5 cases;
  freed blocks are overwritten, and ASan on linux-asan).
- `web_serve_test`: coroutine handlers through `http`'s connection: the connection's
  frames with a 4 KB and an empty handler on both compilers, a throw's 500, a server stop,
  a dropped or half-closed peer stopping its handler, a request pipelined behind one, an
  upstream fetch through the `http` client in the state; Date sent only over a wall
  clock, a served `OPTIONS *` and 501, a prepared head byte for byte the head written
  without it, a body over a `json_limit` answered 413 with the connection kept, and a
  declared length over `max_body` the server's 413 and close (13 cases).
- `web_h2_test`: one table served by `http2`'s server: plain and coroutine routes on one
  connection at once, a coroutine handler's throw a 500 with the connection kept, the
  server's stop reaching an awaiting handler, a prepared head decoding to the fields
  written without it, `web::created`'s Location after the 201 head and its refusals, a
  body over a `json_limit` answered 413 and its stream reset with NO_ERROR before the
  client sent it all, an events route's stream as DATA beside a plain route (7 cases).
- `web_error_test`: error handlers through `http`'s boundary: the default page's kind,
  code, domain, escaped what() and named trace as HTML, plain text by Accept, a
  std::exception with the trace of its throw, one never thrown (no trace), a non-std
  throw, a line cut at its room, a trace cut at the record's size, a coroutine handler's
  failure (with the awaited frames its own boundary gives), a handler two awaits above the
  throw (its coroutines after the machine frames, innermost first, marked awaited), the
  image line, an application's own handler, a router without one, and frame classes: the
  application's starred under a legend in text and shaded in HTML, an awaited frame
  classed by its coroutine, no marks from symbols that cannot class; causes: one wrap (its
  cause's own trace, the shared frames one line), two wraps outermost first, a cause not
  derived from std::exception, a nest deeper than the page names, a coroutine's cause (its
  shared awaited frames one line), a classed page with causes (one legend, spans closed),
  a nest named by the class it was made around, frames elided only from where two traces
  meet (not at an earlier recursion frame they share), a nest never thrown classed by its
  cause; a page with causes past the response buffer arriving whole, and one with no
  buffer left saying it was left out (27 cases).
- `web_refused_0` to `web_refused_17`: a valid table compiles, and one table per
  conflict kind and pattern error fails with its diagnostic, as do two `json_limit`s on
  one route and one on a route that binds no body.
- `web_version_refused_0` to `web_version_refused_2`: one table serves every HTTP version
  (decision 0108 item 13), so a handler naming a version's own request or response type
  (`http2::response&`) fails with its diagnostic.
- `web_coro_refused_0` to `web_coro_refused_3`: a coroutine handler that keeps its rules
  compiles; one without `web::arena&` or the request, or taking a capture or a query by
  reference, fails with the rule's diagnostic.
- `web_match_fuzz`: the router against a reference matcher on 22 routes (an `accepts`
  group, a HEAD route, a `from_text` capture, a 405 whose `Allow` is a union); its seeds
  reach negotiation and each refusal. 300 s, 13.1 million runs, clean, on the 17-route
  table.
- `web_accept_fuzz`: negotiation through the router (three negotiated groups, one within a
  Content-Type beside a route of another) against `fuzz/accept_reference.hpp`, a
  negotiator written apart from `negotiate.cpp`: every Accept value rated as
  `match_accept` rates it (and `match_accepts`, all at once), and the route, 406, 415, 405
  or 404 chosen as the reference chooses; 15 seeds. `web_accept_reference_test` checks the
  reference by hand, and `match_accepts` against it and `match_accept` on 20,000 random
  values from a fixed seed (9 cases).
  300 s on linux-fuzz (ASan and UBSan), 1.0 million runs, clean, 2026-12-15.
- `web_footprint`, `web_footprint_unused`, `web_footprint_absent`: the example links
  nothing outside web's closure, no predicate code when the table has none, none of the
  awaited path when it has no coroutine route, none of the error page or throw-trace (no
  wrap of the runtime's throw) when its state has no error handler, and no static
  initializer of its own; `http`'s example holds nothing of web.
- `web_bench_smoke` checks the generated and hand-written dispatchers agree on every
  request.
- Mutations: `tests/mutations.json`.

## Benchmarks

Measured with `web_bench` against a hand-written dispatcher of the same 14 routes (the
research probe's 12, a `query_is` and a `host` route), 38 requests in turn: matches,
404s, 405s, 415, 406, 501, a 400, a repeated Accept field and both new predicates, each
taking and refusing. The hand-written dispatcher comes twice: bare, doing only what the
table needs, and wrapped with the router's duties (the 501 for an unknown method, the
search for '%', a counter per refusal, a prepared head for every status), which is the
fair comparison.

Instructions per request (callgrind over 1,000 passes of the 38 requests, less a run that
sends none; the load does not change them), 2026-12-16, `-O2`. The twins call the same
Accept, case-blind compare and head helpers as the router, so the ratio is the router's
own overhead:

| Compiler | Generated | Hand-written with duties | Ratio | Bare | Ratio |
|---|---|---|---|---|---|
| Clang 20 | 829 | 801 | 1.035 | 666 | 1.24 |
| GCC 14 | 824 | 803 | 1.026 | 673 | 1.22 |

Before one-pass Accept rating, word-at-a-time compares, inlined folds and the handlers'
heads first, the same requests took 1,064 against 994 (Clang, 1.07) and 1,032 against
955 (GCC, 1.08); the CHANGELOG has each step. Code size of the dispatchers on these 14
routes (`benchmarks/dispatch_size.py`): Clang 8,158 B in 23 functions against the bare
twin's 3,617 B in 4 (2.26), GCC 9,845 B in 11 against 5,082 B in 7 (1.94).

Wall time, Clang 20 (linux-clang, optimized), 2026-12-16, Intel Core i7-4810MQ (2.8 GHz,
8 hardware threads, not pinned), under the measurement lock on a quiet machine (1-minute
load 0.97 to 1.00, no other work), `tools/bench/collect.py --runs 5 web_bench`, fastest
median of five:

| Generated (ns/request) | Hand-written with duties | Ratio | Bare | Ratio |
|---|---|---|---|---|
| 107.8 | 98.9 | 1.09 | 84.6 | 1.27 |

The wall-time ratio to the twin with duties (1.09) is larger than the instruction ratio
(1.035). GCC's wall time is not measured: linux-gcc is a debug preset, and the GCC
instruction counts above come from a one-file `-O2` build.

The numbers below this point predate the fair twin and the two predicates' routes: 12
routes, 32 requests, against the bare dispatcher.

Provisional: the machine was never quiet (the lock refused at load 8 to 12), so these
are pinned single runs at load 8.7 to 9.4, 2026-12-14, Intel Core i7-4810MQ. Clang from
the linux-clang `web_bench`; GCC from the same sources compiled as one file with g++-14
`-O2` (linux-gcc is a debug preset). The time includes building the response:

| Compiler | Generated (ns/request) | Hand-written (ns/request) | Ratio |
|---|---|---|---|
| Clang 20 `-O2` | 230 to 232 | 182 to 186 | 1.25 |
| GCC 14 `-O2` | 244 to 246 | 195 to 198 | 1.25 |

On a quiet machine (2026-12-15, the same machine, the lock held, 1-minute load 0.96 to
0.97, `tools/bench/collect.py --ab` alternating five runs of each, the fastest kept),
Clang 20 `-O2`, before and after the `Allow` values became constants per trie leaf:

| Build | Generated (ns/request) | Hand-written (ns/request) | Ratio |
|---|---|---|---|
| before | 121.8 | 92.6 | 1.32 |
| after | 117.8 | 91.1 | 1.29 |

The generated router is 3.3% faster, the hand-written twin (unchanged code) 1.6%: under
the 5% a single comparison can tell from noise, and in line with callgrind's 2.6% below.

Instructions per request, which the load does not change (callgrind over 1,000 passes of
the 32 requests, less a run that sends none): Clang 917 generated against 789
hand-written (1.16), GCC 885 against 760 (1.16).

Code size of the two dispatchers, everything but the handlers and the helpers both call
(`benchmarks/dispatch_size.py BINARY`):

| Compiler | Generated | Hand-written | Ratio |
|---|---|---|---|
| Clang 20 `-O2` | 7,103 B, 18 functions | 3,747 B, 3 functions | 1.90 |
| GCC 14 `-O2` | 9,657 B, 14 functions | 3,443 B, 5 functions | 2.80 |

Where the difference goes (callgrind, by function): the generated side does work the
hand-written twin skips. It reads every predicate field in one generic pass and tracks
repeats; it reads Accept across repeated fields; it interns the method once; it scans the
path for '%' to decide whether literals need decoding; and it counts each refusal. Its
`Allow` values are constants per trie leaf, as the twin's are (they were built in the
arena: about 200 instructions per 405). Callgrind, 2026-12-15, the same driver before and
after that change: Clang 953 to 928 instructions per request generated against 760
hand-written (1.25 to 1.22), GCC 14 `-O2` 967 to 944 against 760 (1.27 to 1.24); the table
can reach two leaves on one path (`/todos/stats` beside `/todos/{id}`), so it keeps the
arena-built union as well, and Clang's generated code grew from 8,091 to 8,357 B. Each
node is a function of its own, so the code is spread over 18 functions where the twin is
one.

Compile time and code size against the number of routes
(`benchmarks/compile_time.py OUTDIR`: four route shapes under distinct first literals,
`-O2 -c`, one run each; the table a derived struct), 2026-12-14, Intel Core i7-4810MQ,
1-minute load 6 to 8 (provisional, as above):

| Routes | GCC 14 compile | GCC `.text` | Clang 20 compile | Clang `.text` |
|---|---|---|---|---|
| 10 | 1.48 s | 5,487 B | 2.03 s | 5,062 B |
| 50 | 3.00 s | 20,632 B | 5.91 s | 22,226 B |
| 200 | 10.9 s | 80,270 B | 13.7 s | 87,497 B |
| 200, the table an alias (`--alias`) | 52.6 s | 80,270 B | 39.3 s | 87,497 B |

About 1 s of each is the headers. Beyond them the time grows about linearly with the
routes: the trie is built once, and the conflict check, quadratic in the routes,
compares hashes before text. With the table named by an alias every generated function's
name carries every route, which costs GCC almost five times as long at 200 routes ("Known
hazards").
