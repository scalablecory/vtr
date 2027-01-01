# web's tests

What each test covers, the evidence behind the README's Verification.

## Unit tests

- `web_test`: matching, precedence and fall-through, capture syntax and conversion,
  escapes (borrowed, decoded, invalid, no room, reserved ones against a literal), the
  catch-all, dot segments, empty segments, '/', '\' and control bytes refused, 404, 405
  and `Allow` (a leaf's constant with a full arena, a union of leaves, which tables build
  one), HEAD, method case, 501 (before a malformed target's 400) and a routed custom
  method, `OPTIONS *` and "*" otherwise, target forms and the empty path, the Date source
  (an optional one too), `unavailable`'s 503 and Retry-After rounded up to a power of two
  (40 cases).
- `web_match_test`: the matcher without a router (`vtr/web/testing/match_cases.hpp`): each
  path's route and captures, escaped and not, each path an allocation of its own size and
  again inside a longer text that would complete it; texts below a catch-all; refusals'
  methods; more lengths and bytes than one switch has cases; many captures; a segment's
  end and '%' against a loop over the bytes on 20,000 random texts, every octet's escape,
  where the decoded copy is cut; the overlaps of 5,000 random tables against all pairs; a
  text behind an earlier capture, sent escaped, before a later capture or catch-all that
  takes it as it stands: the route, the refusal's status and `Allow` (16 cases).
  `web_match_qemu` (`tests/freestanding/web_match.cpp`) runs the paths in an image.
- `web_match_tables_test`: 40 tables that `match_tables.py` draws at build time, two of
  three without a route of texts alone, 3,000 requests each, most with escapes, against a
  reference that holds each pattern to the path segment by segment: route, captures,
  `Allow` and the refusal's status (1 case). For more tables or others, run the script
  with another first number.
- `web_large_table_test`: 200 routes compile at Clang's default limit of
  constant-evaluation steps, and each takes its path (1 case).
- `web_table_steps_test`: what `vtr/web/testing/table_steps.hpp` reads from a table's tree
  for each route: the length, each character looked at, the text and the capture, on tables
  with a shared length, a catch-all, two characters looked at, a switch behind a capture
  and one behind a shared text (4 cases).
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
  '<', '\') and for no room, a body type's 500 (5 cases).
- `web_page_pieces_test`: a page's pieces as the compiler reads them: a name's place
  between tags, in attributes and in addresses, each kind of place that is refused, HTML
  that a browser would mend, braces, where a piece may end, and the compiler's sentence
  (26 cases). Every attribute of HTML's index has the kind that `web_page_attributes.hpp`
  gives it. `web_page_refused_*` has the compiler say fifteen of the refusals.
- `web_page_test`: what is written for a text, a number and a bool at each place, words
  that would lead to another folder, site, mailbox or number, a layout; a page as a
  handler's result, one that is given up, one that another takes the place of, one that
  finds no buffer, and misuse (16 cases).
- `web_page_browser_test`: every attribute of `web_page_attributes.hpp` with 28 hostile
  values, and 4,000 pages of one to three pieces drawn at random from tags, attributes,
  addresses and fragments of them (`web_page_browser.cpp`), each place with a value of its
  own. A headless browser reads each with harmless values and with the hostile ones, and
  finds the same tags, attributes and addresses, with the value itself in its place; and
  with the booleans all true and some false. It also shows pages whose values name a
  server of another site, which counts what is asked of it. It is first shown pages that
  escape too little and one that does ask, and has to find them out. Skipped without a
  browser.
- `web_event_format_test`: the event stream's lines (data split at LF, CR and CRLF, a
  name and an id, an empty id), a name or id that would start a line refused before a
  byte is written, a buffer one short, comments and `retry` (7 cases).
- `web_events_test`: events routes through `http`'s connection: the stream's head and
  lines, chunked; a list whole and in order; each send's await ending with no response
  buffer held; the table's other routes, 405 and 404 as before; a HEAD's head alone; the
  writer's stop at the client's half-close and reset; a send after the client went false;
  a name that would start a line refused before a byte, alone and in a batch; a route
  failing after its first event reset with the table's error handler not called (a route
  runs only once the head went out); a route naming the request's head given it, before or
  after its state; only a table with one a mixed handler (13 cases); over HTTP/2 in
  `web_h2_test`. When an event leaves, and in how many packets, is in `web-server`'s
  `web_server_units_test`.
- `web_events_linux_test`: one event to a hundred HTTP/1.1 listeners over io_uring leaves
  in fewer than 10 system calls, and each listener hears it (1 case).
- `web_bind_test`: each binding, query defaults and refusals (control bytes and a parameter
  sent twice included), `takes_any_bytes`, the arena's rewind (a rejected route's run
  given back before the request ends, a handler's own mark and rewind), results, response
  overflow, lambdas, controllers, nested groups, derived tables, a handler's throw and
  `on_failure`, integer conversion, `binds_state`, `binds_cause` and a `web::cause` from
  the router's `cause_source` or none; a 401's `WWW-Authenticate` challenge named at
  compile time, including a result's alternative and one with no room for the field turned
  into a 500, and a runtime 401 without a declared challenge turned into a 500; a 507's
  reason on the status line and as the body, and every standard status's reason body (33
  cases).
- `web_refusals_test`: an outcome's word as its text, two outcomes of one status, a 401
  with one; which outcomes a result takes; a state object with `answer_refusal` at the
  router, asked once for each refusal (4 cases). With a server around it:
  `web_server_refusals_test`.
- `web_filter_test`: what a filter passes reaches the handler; its refusal is the answer,
  before the handler's parameters are looked at, with no byte of the body read, and also
  for a handler that does not ask for what it passes; routes outside of the group, unknown
  paths and other methods run none; two filters, in two groups or one, and three, of which
  each refuses in its turn; a status of 0 that a filter hands on; a filter that gives its
  arena back; copies of what was passed; filters and handlers that wait, throw, find no
  memory or lose their connection, and when each passed value goes; the body limit, the
  cause and `Vary` behind a filter; `web::field` in any letter case, absent, and sent
  twice; a handler that drops the request's memory, a status that refuses nobody, and
  state objects that are const (26 cases).
- `web_filter_served_test`: filters behind each version's server, 16 to 24 requests in
  them at once, each answer with the finding of its own request (a finding shared between
  requests fails all three); over HTTP/1.1, 18 forms of a target, OPTIONS, a predicate, a
  refused body that is itself a request, and `Expect: 100-continue`; and a page over each
  version, one that takes another's place too (9 cases).
- `web_pull_test`: a body route makes the router a pulling handler; a body in pieces read
  whole into the arena (one block for a declared length, grown in place or copied when
  chunked; copied at every growth, under four times its size), 413 when the arena's memory
  refuses it, a failed body left to the server, a route without a body answered unread, a
  body route chosen by Accept saying Vary once though matched twice, a `json_limit`: a
  declared length over it refused before a byte is read, a chunked body as soon as it
  passes it, a body given whole, exactly the limit taken, and the cause a host's source
  held at the router's call bound by a body route's handler after its body is read and by
  a bodyless route of the table, the source holding none after; a `web::body_bytes` route
  beside a described-body route gets its whole body, and a route binding the request sees
  no raw body in a table with a body route or without one; a `web::body_reader&` route
  reads a body larger than the arena as pieces arrive, reads an empty piece when the
  request has no body, and a bodyless route beside it reads no body (19 cases).
- `web_fetch_test`: a fetch by name on the simulator: the answer in the arena, the Host
  field, each connector outcome, not HTTP, a hang-up, too large, a silent upstream and its
  timeout decided per get, a stop, no arena room, a refused target, an empty pool, a
  `fetch_hook` hearing a get's start with its cause, its connection and its end once (and
  no step for one that never connects), a reported get's connect given the get's own
  operation and an unreported one's none, and a reported get's connect watched: the hook
  hears the SYN-ACK's wait until the initial RTO, and none through a connector without
  `connect_watched` (18 cases).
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
  the request stays usable after the take (5 cases; freed blocks are overwritten, and ASan
  on linux-asan).

## Through a server

- `web_serve_test`: coroutine handlers through `http`'s connection: the connection's
  frames with a 4 KB and an empty handler on both compilers, a throw's 500, a server stop,
  a dropped or half-closed peer stopping its handler (with or without a body, streamed or
  whole, chunked too), a request pipelined behind one without stopping it, an upstream
  fetch through the `http` client in the state; Date sent only over a wall clock, a
  served `OPTIONS *` and 501, a prepared head byte for byte the head written without it, a
  body over a `json_limit` answered 413 with the connection kept, and a declared length
  over `max_body` the server's 413 and close (23 cases).
- `web_h2_test`: one table served by `http2`'s server: plain and coroutine routes on one
  connection at once, a coroutine handler's throw a 500 with the connection kept, the
  server's stop reaching an awaiting handler, a prepared head decoding to the fields
  written without it, `web::created`'s Location after the 201 head and its refusals, a
  body over a `json_limit` answered 413 and its stream reset with NO_ERROR before the
  client sent it all, an events route's stream as DATA beside a plain route (7 cases).
- `web_error_test` (39 cases): error handlers through `http`'s boundary.
  - Functions of the application's inlined into one of the platform's and into one of its
    own. That a compiler's own inlining is named so: `hello_inlined_linux` and
    `hello_inlined_qemu` (tests/hello-minimal).
  - What is said: the kind, code, domain and escaped what() as HTML, plain text by Accept;
    a std::exception, one never thrown (no calls), a non-std throw; a line cut at its
    room, a trace cut at the record's size; the image line; an application's own handler,
    and a router without one.
  - Coroutines: a handler's own failure, one two awaits above the throw (its coroutines
    after the calls, innermost first, each line's address the record's), and the layout's
    order: the calls, what awaits them, what ran them. The running coroutine's place is
    where it begins, without its text; with `VTR_ASYNC_FRAMES` a waiting one's is where
    it waits, with that line's text, and a handler that is no coroutine is followed by the
    server's coroutines.
  - Whose code: the application's starred in text and shaded in HTML, the platform's
    folded and counted, an awaited frame classed by its coroutine, no marks from symbols
    that cannot class; names in a fold escaped and cut.
  - Causes: how two exceptions relate said first, the root cause named, the headings a
    screen reader lists, two wraps, a cause that is no std::exception (also when what
    wraps it is a cause itself), a nest deeper than the page names, a nest never thrown;
    calls shared by two traces said once, only from where the two meet.
  - Places and source lines: with an application's call alone, escaped; the switches off
    and on again between two requests, by a handler while another request waits, and a
    page compiled without source.
  - Memory: a page past the response buffer arrives whole; with no buffer left it says
    that it was left out.

## Compile-time refusals

- `web_refused_0` to `web_refused_20`: a valid table compiles, and one table per
  conflict kind and pattern error fails with its diagnostic, as do two `json_limit`s on
  one route and one on a route that binds no whole body; the removed bare
  `web::unauthorized()` form, an empty challenge, and `web::status_of<401>` each fail.
- `web_filter_refused_0` to `web_filter_refused_32`: groups with filters that keep every
  rule compile. A filter fails that passes what a body, a path, a query or a field could
  give a handler; that stands behind a route or in no group; that takes some of the
  captures, the body, the request or the response; that passes what another one of the
  route passes, or the type of a state object. So does a handler, an earlier filter, a
  member function of the passed type or an events route's function that takes what no
  filter before it passes; whatever takes it in a form that could change it; a body read
  into a base of it; a query whose type has a `from_text` that may throw; a filter that is
  a member function, before the one that passes its object; one that declares an outcome
  under 400; and an events route in such a group, also in a group further in.
- `web_filter_nobody_refused_0` to `web_filter_nobody_refused_29`: a filter whose
  `web::result` holds a struct of the program compiles. One fails that passes what can
  also mean nobody (an optional, a pointer of each kind, a bool, an expected, an error
  code, an iterator, a list, a variant, a pair, a task, another result, a problem, a
  status or an outcome), alone or in a result, or a struct without any refusal.
- `web_version_refused_0` to `web_version_refused_2`: one table serves every HTTP version
  (decision 0108 item 13), so a handler naming a version's own request or response type
  (`http2::response&`) fails with its diagnostic.
- `web_coro_refused_0` to `web_coro_refused_3`: a coroutine handler that keeps its rules
  compiles; one without `web::arena&` or the request, or taking a capture or a query by
  reference, fails with the rule's diagnostic.

## Fuzzing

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
  values from a fixed seed (9 cases). 300 s on linux-fuzz (ASan and UBSan), 1.0 million
  runs, clean, 2026-12-15.

## Footprint and benchmark

- `web_footprint`, `web_footprint_unused`, `web_footprint_absent`: the example links
  nothing outside web's closure, no predicate code when the table has none, none of the
  awaited path when it has no coroutine route, none of the error page or throw-trace (no
  wrap of the runtime's throw) when its state has no error handler, and no static
  initializer of its own; `http`'s example holds nothing of web.
- `web_bench_smoke` checks the generated and hand-written dispatchers agree on every
  request.

## The usage guide's examples

`web_first_runs` serves `examples/lamps.hpp` with an events route over io_uring's sockets
to Python's `http.client` and a raw socket (`examples/web_first.py`); `web_lamps_test_runs`
asks the same table through `web::testing::ask`. Both compare their output with their
`.out` file, as `web_example_runs` does for `examples/web_example.cpp`, the program the
footprint gates measure.

Mutations: `tests/mutations.json`.
