# web

Status: experimental (0.1.0). Decision 0101.

Names: target `vtr::web`, include `<vtr/web/...>`, namespace `vtr::web`.

A typed router over `http`'s plain handler: the route table is a type, matched by code
generated at compile time from its patterns' texts, and each route's captures, query
parameters, state and request are bound to its handler's parameters. Overlapping routes
are compile errors; refusals (400, 404, 405 with `Allow`, 406, 415, 501) are values. It is
freestanding, allocates only from the request's arena, and does no I/O of its own: `http`
serves it, and a coroutine handler awaits what the application's state gives it. The hosts
that run an application file as a Linux process, a UEFI image or a twin (`web::run`) are
compositions in `platforms/web-host/`, not here. [USAGE.md](USAGE.md) shows it in use.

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
  `web::required_query`; a parameter sent twice is 400.
- `web::field<"authorization">`, a header field by name: its value and whether it was
  there; one sent twice is 400.
- Filters: `web::filter<who_asks>` at the head of a `web::group` runs before each route of
  that group, binds what a handler does, and may be a coroutine. It returns a
  `web::result<customer, web::unauthorized_t<"Bearer">>`, say: the customer is given to
  the handlers that ask for it (`const customer&`, or a copy), and a refusal is the
  answer, after which no handler runs. It runs for every route of the group, also for one
  whose handler does not take what it found. A handler that asks for a `const customer&`
  outside of the group does not compile, nor does a filter that passes what can also mean
  nobody (a `std::optional`, a pointer), or a type that a request's body, path, query or
  field could give as well.
- Coroutine handlers: a handler returning `web::handler_task<T>` awaits I/O before it
  answers; its frame lives in the request's arena (500 when it does not fit), and the
  response is buffered until it finishes. The router is then `http`'s awaited handler
  kind.
- Results: text, `web::status`, the named statuses, `web::unauthorized<"Bearer">()` (401
  with `WWW-Authenticate`), `web::unavailable(seconds)` (503 with Retry-After),
  `web::created(value, location)` (201 with a body and a run-time Location after the
  prepared head; 500 for a location with a byte no URI holds), and
  `web::result<T, Errors...>` whose declared outcomes are the only ones it can hold; a 401
  names its challenge at compile time (`web::unauthorized_t<"Bearer">`). A runtime 401
  with no declared challenge (`web::status{401}` or a wildcard result holding it) is
  answered 500 Internal Server Error (RFC 9110 15.5.2).
- Body parameters (`bind.hpp`, `request_body.hpp`): a handler gets the request body only
  through a parameter that asks for one: a described type (`body_parameter`, below),
  `web::body_bytes` (the whole body in the request's arena; 413 when it does not fit), or
  `web::body_reader&` (a coroutine handler reads pieces as they arrive with
  `co_await body.read()`; a body larger than memory stays streamed). The request a handler
  binds has an empty body whichever routes stand beside it. A table with a body route
  makes the router a pulling handler (`http::pulling_handler`): the server calls it after
  the head, and only the chosen whole-body route's body is pulled into the request's arena
  before its parameters bind; no other route reads the body.
- Adapter points for body types (`body_parameter`, `body_writer`): `web-json`'s
  `<vtr/web/json.hpp>` makes JSON-described types parameters read from the body and
  results; a program without an adapter has none of it.
- A body limit per route (`web::json_limit<N>`, decision 0108 item 5): past it 413 (RFC
  9110 15.5.14), a declared length refused before a byte is read, a body without one as
  soon as the bytes read pass N. It applies to a whole-body route (`web::body_bytes` or a
  described type), not a `web::body_reader&` one. The server's `max_body` still applies
  first, with its own 413, so the route's limit is in effect the smaller one; a limit
  above `max_body` changes nothing and is not refused, since `max_body` is a run-time
  setting the table cannot see. What the router leaves unread is the server's: HTTP/1.1
  reads and discards it (at most `max_body`) and keeps the connection, HTTP/2 resets the
  stream with NO_ERROR after the 413 (RFC 9113 8.1). A table without a `json_limit` has
  none of its code.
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
  standard 500 page (HTML or text by Accept, escaped). It says first what was thrown, and
  within that what it was thrown while handling, up to three causes of a
  `std::throw_with_nested` nest with the root cause named (decision 0107 item 8); then,
  for each exception, the calls that led to it and the coroutines that awaited the one it
  left (throw-trace, items 1 to 3), those of the first thrown first, what two share said
  once. With `VTR_ASYNC_FRAMES` (items 4 and 5) the coroutines are those of the running
  one at the throw, wherever it was caught, and each waiting coroutine of the
  application's is shown waiting at the line of its await. With symbols that class frames,
  the application's calls are shaded, each with its file, line and source line, those the
  compiler inlined too, and the platform's are folded (item 10a); the router then calls
  each handler from a function of its own, or the throws of two handlers could become one.
  At the end is all of it as text with addresses, the application's calls starred, which
  is also the answer to a client that asks for text. Opt-in: without one nothing of it is
  linked; a program that passes one links throw-trace's capture (`vtr_app(... TRACES)`),
  or fails to link. Its `shown` and `source_lines` switch the page and the source lines at
  run time; `basic_error_page_without_source` is the page in a program that holds no
  source line.
- Fetching from another web server by name, for a coroutine handler: resolve, connect,
  one request on a fresh `http` client, the status, Date field and body in the arena, and
  every way it ends a `fetch_status` value.

API: `vtr/web/routes.hpp` (`route`, `routes`, `group`, `get`, ..., `route_count`),
`vtr/web/filters.hpp` (`filter`), `vtr/web/router.hpp` (`router`, `router_stats`,
`route_name`, `binds_state`, `date_source`, `binds_cause`), `vtr/web/cause.hpp` (`cause`,
`cause_source`), `vtr/web/wall_clock.hpp` (`wall_clock`, `wall_time`, `time_status`,
`time_source`, `replaced_time_source`), `vtr/web/time_page.hpp` (`format_time`,
`format_server`, `clock_system`, `format_status`, `time_status_page`), `vtr/web/fetch.hpp`
(`basic_fetcher`, `fetched`, `fetch_status`, `fetch_config`, `fetch_hook`,
`no_fetch_hook`, `fetch_trace`, `fetch_step`), `vtr/web/bind.hpp` (`arena`, `query`,
`required_query`, `field`, `from_text`, `takes_any_bytes`), `vtr/web/predicates.hpp`,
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
host's event log, and where the connector has `connect_watched` (`dns::connector` over
netstack's streams) the get is its connect's watch: `connect_waiting` hears the wait for
the SYN-ACK with its retransmission deadline (decision 0244 amendment A4).

Examples: the usage guide's (`examples/web_first.cpp`, the lamps of `examples/lamps.hpp`
served with an events route; `examples/web_lamps_test.cpp`, the same table asked without a
server), and `examples/web_example.cpp` (a REST table with a query parameter, a result
type, a controller and a lambda, driven with requests as the server would give them),
which the footprint gates measure.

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
- `include/vtr/web/filters.hpp`: `filter`, and what does not compile about one.
- `include/vtr/web/detail/behind.hpp`: how the router runs a route's filters, and keeps
  what they passed.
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
  `required_query`, `field`, `body_parameter`.
- `include/vtr/web/request_body.hpp`: `body_bytes` (the whole body as a handler
  parameter) and
  `body_reader` (a coroutine handler's reader for the body as it arrives).
- `include/vtr/web/predicates.hpp`: `header`, `content_type`, `accepts`, `host`,
  `query_is`; the route option `json_limit`.
- `include/vtr/web/results.hpp`: `status`, `status_of`, the named statuses,
  `unavailable`, `result`; an outcome's word (`status_of<409, "sold_out">`).
- `include/vtr/web/refusals.hpp`: `refusal_handler` (a state object that writes the body
  of every refusal), `refused`, `with_status`.
- `include/vtr/web/detail/refuse.hpp`: how its answer is written.
- `include/vtr/web/html.hpp`: `html`, static HTML text as a handler result (text/html; a
  page with no buffer left for it is a 500; decision 0116 item 2).
- `include/vtr/web/page.hpp`: `page`, HTML made from pieces as a handler result, with what
  is put in escaped by its place (decision 0290); `src/page.cpp`: what it writes.
- `include/vtr/web/detail/page_piece.hpp`: reads a piece while compiling: the place of
  each name in it, and what is refused.
- `include/vtr/web/detail/page_words.hpp`: the tags and attributes of HTML, and what a
  value in each may do.
- `include/vtr/web/detail/page_closed.hpp`: whether a script or a style in a piece ends at
  the same place when a browser reads it as tags.
- `include/vtr/web/detail/page_address.hpp`: the same for an address in a piece.
- `include/vtr/web/detail/page_fault.hpp`: what is refused, and the compiler's sentences.
- `include/vtr/web/detail/page_values.hpp`: the members of a struct that a piece names.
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
- `include/vtr/web/detail/table.hpp`: flattening a table, and what is worked out of it
  while compiling: its tree, overlaps, methods and predicate fields.
- `include/vtr/web/detail/tree.hpp`: how the patterns' texts are told apart (decision
  0259): the tree of lengths, bytes and comparisons.
- `include/vtr/web/detail/overlap.hpp`: which patterns share a path, the conflict rules
  and their diagnostics.
- `include/vtr/web/detail/match.hpp`: the generated matcher: a function per node of the
  tree, captures, and the second walk of a path with escapes.
- `include/vtr/web/detail/words.hpp`: a path's comparison, a segment's end and '%', by
  words; decoding the escapes of unreserved characters.
- `include/vtr/web/detail/choose.hpp`: which of a path's routes takes the request: method,
  predicates, negotiation; the state of a match.
- `include/vtr/web/testing/match_cases.hpp`: tables and paths for the matcher, with the
  route and captures each gives, for its hosted test and its image's.
- `include/vtr/web/testing/table_steps.hpp`: how a table's routes are told apart, read
  from the tree that the compiler made, for a test or a picture.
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
  `no_symbols`, `basic_error_page`, `basic_error_page_without_source`.
- `src/error_page.cpp`: the default error page: the layout and its style, the text (which
  the layout has at its end), escaping, the `image:` line when the symbols describe their
  image, each call's class, place and source line when they give them, the causes, the
  calls that two traces share said once.

## Ownership, cancellation, allocation

A router holds a reference to each state object given to its constructor; they must
outlive it. One given as const goes to handlers that take `const S&` alone. Matching
borrows from the request: captures, query values and predicate fields are views into the
request's head until bound. A capture or query value without an escape is bound as a view
into the request; one with an escape is decoded into the request's arena (`uri::decode`),
once, after its route is chosen. The `Allow` field of a 405 and of `OPTIONS *` is a
constant built at compile time, one per method set of a pattern's routes
(`detail/allow.hpp`); only a 405 whose path reached patterns of different sets (a table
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
coroutine handler's request waits, body or not, `http` reads the connection for the
peer's end of stream or reset (decision 0102 item 8), so what the handler awaits ends then
rather than at its own deadline.

What a filter passes lives until the handler's result has been written, in the frame of
the task that runs the request (below); of several, the last goes first, since it may
refer to an earlier one. A view in it follows the rule of a handler's text: of state, of
the request or of the arena. When the connection ends while a filter or the handler waits,
both its frame and what was passed go. A filter's `web::arena&` is one of its own: it
starts in that frame, takes more from the memory that the request's arena draws from, and
goes with what the filter passes. So a handler that takes the request's arena and gives it
back takes nothing from what a filter keeps in its own, and a filter that calls
`release()` gives back what it took itself, never the request's head or what an earlier
filter found. A coroutine filter must not: its frame lies in the arena that it takes, as a
coroutine handler's does.

A filter that returns a status which is no refusal (under 400, or over 599), as the 200 of
another server that it hands on, throws `invalid_argument`, whose text names the filter
(domain `web`): the request is answered with 500 and counted as a handler's throw is. A
result that declares such a status does not compile.

When a filter refuses, the router has read no byte of the body. In a table in which some
route takes a body, none has been read at all but what came with the head. In any other
table the server has read the whole body before it calls the router, as it does without a
filter: a stranger's upload is taken up to `max_body` before the 401 goes out.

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
is 500, and the default error page then says it was left out. A router whose state holds a
refusal handler (`refusals.hpp`) writes no body for a refusal until the request's way out,
where it asks that object once; a body for which there is no buffer gives way to the
reason phrase, with the refusal's status. `time_status_page` and the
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
- The tree and the route information are constant data; a router object holds its state
  references and its counters (`router_stats`, the last route).
- An events route: the router's `stream()` frame and the route handler's frame per
  stream, and one frame per `event_writer` send while it is awaited, each from
  `vtr::task`'s allocation (`vtr/coro/frame.hpp`); the server holds at most one response
  buffer for the stream.
- Per request, on the stack: a view and a pointer per segment of the deepest pattern, the
  fields and query parameters the predicates read, and a few words of bookkeeping. A path
  with an escape that no route took as it stands is walked again over a copy on the stack:
  a segment more than the deepest pattern has, each two characters longer than the longest
  literal segment ("false" at least).
- Coroutine frames: one per coroutine handler call, in the request's arena (when the
  handler binds the request, in an arena apart over the same memory, with the
  `frame_arena` itself), none of the router's own; a
  frame larger than a page is a run of its own size. The connection's frames do not grow
  with the handlers: `web_serve_test` measures the same frames with a handler holding 4 KB
  as with one holding nothing (GCC 14 `-Og`: 12 frames, 5,224 B in all, the largest 1,032
  B; Clang 20 `-O2`: 1 frame of 6,656 B, every connection coroutine elided into it), the 4
  KB in the arena. A `vtr::task` a handler awaits at once is elided into the handler's
  frame under Clang and comes from coro's default pool under GCC.
- A table with a filter has one more frame for a request whose route has a filter, reads a
  whole body or has a coroutine handler: it holds what the filters passed, and comes from
  `vtr::task`'s allocation. For each filter that takes a `web::arena&` the frame has 1 KiB
  of room, where that arena starts. The route is looked up again for each filter and for
  the handler. A table without a filter has none of this.
- A fetch: the connector's and the client's coroutines, awaited from the handler (elided
  into its frame under Clang: `platforms/web-host/README.md`); two pool buffers; the body's
  `max_body` bytes in the arena (default 4096).
- A page's piece has 32 KB at most, a compile error above. The compiler reads it in 0.8 s;
  one made mostly of long addresses can meet Clang's own limit for constants
  (`-fconstexpr-steps`) from about 10 KB on, and is then given in two.
- Compile time grows with the table: 6 to 8 s for 200 routes ("Benchmarks").

## Known hazards

- A table named by an alias (`using api = web::routes<...>`) puts every route in every
  generated function's name: at 200 routes GCC takes four times as long and the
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
- A coroutine handler's peer watch (`http`, decision 0102 item 8): the connection reads
  its buffer's spare room while the handler waits, body or not, so a request whose body
  fills the buffer with no room left is not watched while the handler leaves it unread.
  A client that half-closes after its request is taken for gone (its handler's stop
  requested; the answer still goes out); a pipelined request ends the watch. While the
  connection reads its buffer for the watch, `request::detach()` is refused.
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

- A filter is asked only once a route is found, so a stranger can tell a path that exists
  (401) from one that does not (404), and a method that a path has from one that it has
  not (405 names them).
- A filter guards the routes in its group and no others: a route for the same data that is
  written outside of the group is open. It compiles as long as its handler does not ask
  for what the filter passes.
- A page (`page.hpp`) escapes for the browser, not for the page's scripts: a script that
  puts an attribute's text into `innerHTML`, or a library that runs attributes of its own
  as programs, takes a stranger's text for more than text.
- A page has the response that it is written into to itself: it drops what stands there
  when it begins, another page too, which then writes nothing more. One that a handler
  does not return is taken out again, and so is all that the handler wrote beside it.

## Not supported

- A coroutine handler that streams its response: the response is buffered until it
  finishes. An events route (`web::events`) is the one streamed route kind.
- An events route with captures, predicates or a body: its path is literal, and a GET or
  HEAD takes it only spelled as written (an escaped spelling is answered 404).
- Capture type annotations in the pattern (`{id:u32}`): refused as an invalid capture
  name; the type is the handler's parameter.
- HTML from a stranger in a page (a comment with bold words), a link to an address that a
  stranger typed, and values in a page's scripts and styles; nor a `nonce` for a script,
  which a content security policy may ask for.
- A refusal's body as a page (`refusals.hpp`): it is written before there is a page.
- Something that runs after a group's handlers.
- A filter that redirects, to a page to sign in on say: it refuses with a 4xx or 5xx.
- An events route behind a filter: a compile error. Its function takes the request's head
  and has to look for itself.
- JSON bodies and results in `web` itself: they are the `web-json` adapter's
  (`libraries/net/web-json`).
- Routes that overlap by design (a fallback beside a specific route): a compile error.
- A field predicate's comparisons other than exact (`header`) and media type
  (`content_type`).

## Verification

Each test and what it covers is in [`tests/README.md`](tests/README.md).
- Matching, captures, escapes, refusals and `Allow` (40 cases of `web_test`); the matcher
  by itself, its reads within the path, a table's overlaps against all pairs of random
  ones (16 cases of `web_match_test`), 40 tables drawn at random against a reference (1
  case of `web_match_tables_test`), its paths in an image, 32-bit ones too
  (`web_match_qemu`), 200 routes at Clang's default limit (`web_large_table_test`), and
  the steps read from a table's tree (4 cases of `web_table_steps_test`); bindings (33
  cases of `web_bind_test`); predicates and negotiation (20 cases of
  `web_predicates_test`); prepared heads, `created`, the wall clock and its page.
- Coroutine handlers at the router (13 cases of `web_coro_test`) and through `http`'s
  connection (23 cases of `web_serve_test`); events routes (12 cases of
  `web_events_test`); bodies pulled into the arena; one table over HTTP/2 (7 cases of
  `web_h2_test`); error pages (39 cases of `web_error_test`); fetching by name.
- An outcome's word, and refusals in the program's own form (4 cases of
  `web_refusals_test`, and `web-server`'s `web_server_refusals_test`).
- Filters and `web::field` (26 cases of `web_filter_test`), and behind the servers of
  HTTP/1.1, HTTP/2 and HTTP/3 (7 cases of `web_filter_served_test`).
- Pages: how a piece is read (24 cases of `web_page_pieces_test`), what is written for a
  value and what becomes of a page (16 cases of `web_page_test`), and in a real browser
  each attribute of HTML and 4,000 pages drawn at random, all with hostile values
  (`web_page_browser_test`).
- Compile-time refusals: `web_refused_*`, `web_page_refused_*`, `web_filter_refused_*`,
  `web_filter_nobody_refused_*`, `web_version_refused_*`,
  `web_coro_refused_*`.
- `web_match_fuzz` against a reference matcher, `web_accept_fuzz` against a reference
  negotiator; footprint gates for what a table does not name.
- The usage guide's examples compare their output (`web_first_runs`,
  `web_lamps_test_runs`). Mutations: `tests/mutations.json`.

## Benchmarks

Measured with `web_bench` against a hand-written dispatcher of the same 14 routes (the
research probe's 12, a `query_is` and a `host` route), 38 requests in turn: matches,
404s, 405s, 415, 406, 501, a 400, a repeated Accept field and both new predicates, each
taking and refusing. The hand-written dispatcher comes twice: bare, doing only what the
table needs, and wrapped with the router's duties (the 501 for an unknown method, the
search for '%', a counter per refusal, a prepared head for every status), which is the
fair comparison.

Instructions per request (callgrind over 1,000 passes of the 38 requests, less a run that
sends none; the load does not change them), 2026-12-25, one-file builds with `-O2`. The
twins call the same Accept, case-blind compare and head helpers as the router, so the
ratio is the router's own overhead, or its gain:

| Compiler | Generated | Hand-written with duties | Ratio | Bare | Ratio |
|---|---|---|---|---|---|
| Clang 20 | 748 | 849 | 0.88 | 713 | 1.05 |
| GCC 14 | 786 | 860 | 0.91 | 728 | 1.08 |

The generated router needs fewer than the twin with the same duties partly because it no
longer searches each path for '%', which the twin does. Finding a route alone, without the
handler and the response, takes 65 instructions on hello-web's 18 routes, 87 on these 14
and 254 on 200 routes (Clang; decision 0259). Code size of the dispatchers on these 14
routes (`benchmarks/dispatch_size.py`): Clang 9,275 B in 41 functions against the bare
twin's 3,957 B in 4 (2.34), GCC 10,590 B in 20 against 5,082 B in 7 (2.08).

Wall time: Clang 20 (linux-clang, optimized), 2026-12-25, AMD Ryzen 9 5950X (32 hardware
threads, under WSL2, not pinned), under the measurement lock (1-minute load 0.90 to 0.94),
`tools/bench/collect.py --runs 5 --ab-rev 97e2093e9 web_bench`, fastest median of five;
"before" is the same benchmark with the matcher before decision 0259:

| | Generated (ns/request) | Hand-written with duties | Ratio | Bare | Ratio |
|---|---|---|---|---|---|
| Now | 41.3 | 48.0 | 0.86 | 38.6 | 1.07 |
| Before | 49.7 | 49.6 | 1.00 | 40.0 | 1.24 |

The hand-written twins did not change, so their 3 to 4% is what two runs differ by.
Finding a route alone takes 9.4 ns on hello-web's 19 routes (18.9 before, on 18) and 32.0
on 200 (61.3 before), hits in unpredictable order; the other tables, GCC and other kinds
of path are in decision 0259.

GCC's wall time is not measured: linux-gcc is a debug preset.

A route whose path another pattern may also take (`/todos/stats` beside `/todos/{id}`)
goes on after a refusal and builds the union of the methods for `Allow` in the arena;
every other route's `Allow` is a constant.

Compile time and code size against the number of routes
(`benchmarks/compile_time.py OUTDIR`: four route shapes under distinct first literals,
`-O2 -c`, the better of two runs, the alias one; the table a derived struct), 2026-12-25,
AMD Ryzen 9 5950X, 1-minute load 6 to 9 (provisional: other builds were running):

| Routes | GCC 14 compile | GCC `.text` | Clang 20 compile | Clang `.text` |
|---|---|---|---|---|
| 10 | 1.14 s | 9,188 B | 1.62 s | 7,615 B |
| 50 | 2.28 s | 31,983 B | 2.78 s | 25,671 B |
| 200 | 6.22 s | 110,109 B | 7.60 s | 89,062 B |
| 200, the table an alias (`--alias`) | 25.8 s | 110,109 B | 15.9 s | 89,062 B |

About 1 s of each is the headers. Beyond them the time grows about linearly with the
routes. With the table named by an alias every generated function's name carries every
route, which costs GCC four times as long at 200 routes ("Known hazards").

A filter costs code, since the table is matched anew for it and for the handler
(`--filters N`, 50 routes in one group; 2026-12-29, the same machine, 1-minute load 7,
provisional):

| Filters | GCC 14 compile | GCC `.text` | Clang 20 compile | Clang `.text` |
|---|---|---|---|---|
| none | 3.09 s | 31,994 B | 3.01 s | 25,967 B |
| 1 | 4.84 s | 100,256 B | 5.44 s | 91,753 B |
| 3 | 6.07 s | 121,917 B | 8.29 s | 119,885 B |

A page of twelve rows with a number and a text in each (`benchmarks/web_page_bench.cpp`,
1,117 bytes), beside the same page written by hand with a function that escapes
(linux-clang, 2026-12-29, the same machine, three runs of each, 1-minute load 9,
provisional):

| | Time | Instructions (callgrind) |
|---|---|---|
| from pieces | 446 to 449 ns | 8,256 |
| by hand | 552 to 560 ns | 8,475 |

The hand-written one took 440 to 447 ns before another commit that left it as it is, so
its time says that the two are alike, not that pieces are faster.
