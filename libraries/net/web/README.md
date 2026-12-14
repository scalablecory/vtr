# web

Status: experimental (0.1.0). Decision 0101.

Names: target `vtr::web`, include `<vtr/web/...>`, namespace `vtr::web`.

A typed router over `http`'s plain handler: the route table is a type, matched by code
generated at compile time from a trie of its patterns, and each route's captures, query
parameters, state and request are bound to its handler's parameters. Overlapping routes
are compile errors; refusals (400, 404, 405 with `Allow`, 406, 415) are values. It is
freestanding, allocates only from the request's arena, and does no I/O: `http` serves
it. Coroutine handlers and the host compositions are not here yet.

- Tables of `get`, `post`, `put`, `patch`, `delete_`, `head`, `options` routes, nested in
  groups and controllers; handlers are functions, member functions or captureless
  lambdas.
- Patterns of literals, typed captures (`{id}`, typed by the handler's parameter) and a
  trailing catch-all (`{path...}`); literals take precedence over captures.
- Predicates: `header`, `content_type`, `accepts` (negotiated per RFC 9110 12.5.1),
  `host`, `query_is`; their fields read once, none read when no route has one.
- Bindings: state objects by type, `web::arena`, the request and the response, captures,
  `web::query` with a default and `web::required_query`.
- Results: text, `web::status`, the named statuses, and `web::result<T, Errors...>`
  whose declared statuses are the only ones it can hold.
- HEAD served by GET routes; `Allow` built from the routes the path matched.

API: `vtr/web/routes.hpp` (`route`, `routes`, `group`, `get`, ..., `route_count`),
`vtr/web/router.hpp` (`router`, `router_stats`, `route_name`), `vtr/web/bind.hpp`
(`arena`, `query`, `required_query`, `from_text`), `vtr/web/predicates.hpp`,
`vtr/web/results.hpp` (`status`, `status_of`, `result`, `not_found`, ...),
`vtr/web/negotiate.hpp` (`match_accept`, `accept_weight`, `media_type_of`).

```cpp
web::result<todo_view, web::not_found_t> find(store& db, std::uint32_t id);
struct api : web::routes<web::get<"/", hello>,
                         web::get<"/todos", list>, // list(store&, web::query<"limit", unsigned, 10>)
                         web::get<"/todos/{id}", find>,
                         web::post<"/todos", add, web::content_type<"application/json">>,
                         web::get<"/ping", [] { return "pong\n"; }>> {};
web::router<api, store> app(db); // an http::handler: http::serve(..., app, ...)
```

Example: `examples/web_example.cpp` (a REST table with a query parameter, a result
type, a controller and a lambda, driven with requests as the server would give them).

Standards: RFC 9110 (HTTP semantics: 9.3.2 HEAD, 12.5.1 Accept, 15.5.6 405 and
10.2.1 Allow); RFC 3986 (path segments and their percent-encoding, through `uri`).

Untrusted input: request targets, methods and fields from HTTP clients; fuzzed by
`web_match_fuzz`.
Footprint gate: `web_footprint`.

## Files
- `include/vtr/web/routes.hpp`: `route` and its method aliases, `group`, `routes`,
  `route_count`.
- `include/vtr/web/router.hpp`: `router`, `router_stats`, `route_name`; the request's
  path from the target, the refusals.
- `include/vtr/web/bind.hpp`: `arena`, the `from_text` concept, `query`,
  `required_query`.
- `include/vtr/web/predicates.hpp`: `header`, `content_type`, `accepts`, `host`,
  `query_is`.
- `include/vtr/web/results.hpp`: `status`, `status_of`, the named statuses, `result`.
- `include/vtr/web/negotiate.hpp`: Accept ranges and weights, media types.
- `include/vtr/web/detail/pattern.hpp`: `fixed_string`, the pattern parser, capture
  kinds and their syntax, the limits.
- `include/vtr/web/detail/handler.hpp`: a handler's parameters and the capture kinds
  they give.
- `include/vtr/web/detail/table.hpp`: flattening a table, the conflict rules and their
  diagnostics, the trie built by constant evaluation.
- `include/vtr/web/detail/match.hpp`: the generated matcher: node functions, method,
  predicates, negotiation.
- `include/vtr/web/detail/invoke.hpp`: binding a chosen route's parameters and writing
  its result.
- `include/vtr/web/detail/respond.hpp`: status bodies, text, `Allow`.
- `src/negotiate.cpp`: Accept parsing and media-type comparison.
- `src/respond.cpp`: status reasons, the response writers, `Allow`.

## Ownership, cancellation, allocation

A router holds a reference to each state object given to its constructor; they must
outlive it. Matching borrows from the request: captures, query values and predicate
fields are views into the request's head until bound. A capture or query value without
an escape is bound as a view into the request; one with an escape is decoded into the
request's arena (`uri::decode`), once, after its route is chosen. The `Allow` field of a
405 is built in the same arena. Every such view lives as long as the request; a handler
that keeps one copies it. The router allocates nothing else, holds no buffer, and has no
coroutine: nothing to cancel.

### Errors

`router::operator()` throws nothing of its own and has no `try`: a refusal is a value,
written as the response (decision 0096 item 4: a client chooses how often it sends a bad
request), and counted in `router_stats`. What a handler throws passes through unchanged,
the response as the handler left it; `http`'s handler boundary catches it and calls
`router::on_failure(head, thrown)`, which counts it and records the route that was
running (`last_failure`). A binding that fails (400 for a bad escape, an overflow or a
required query; 500 when the arena cannot hold a decoded value) rewinds the arena to its
mark before the route's bindings. A body larger than the response buffer is 500. There
is no conversion boundary in this component.

## Limits and frames

- Per pattern: `detail::max_segments` segments; per route: `detail::max_predicates`
  predicates; per table: `detail::max_routes` routes and 32 distinct methods. Each is a
  compile error when exceeded.
- The trie and the route information are constant data; a router object holds its state
  references and its counters (`router_stats`, the last route).
- Per request, on the stack: one view per trie level, the fields and query parameters
  the predicates read, and a few words of bookkeeping.
- No coroutine frames: plain handlers only.
- Compile time grows with the table: about 30 s for 200 routes ("Benchmarks").

## Known hazards

- A table named by an alias (`using api = web::routes<...>`) puts every route in every
  generated function's name: at 200 routes GCC takes twice as long and the symbols run
  to kilobytes. Name it as a struct derived from the table (`struct api :
  web::routes<...> {};`).
- A header predicate compares the field's first value only; a client that repeats the
  field is judged by its first.

## Not supported

- Coroutine handlers (an awaited handler kind): a handler returning a task does not
  compile; the matcher's sink is the seam for one.
- Capture type annotations in the pattern (`{id:u32}`): refused as an invalid capture
  name; the type is the handler's parameter.
- Group filters (before and after a group's handlers).
- JSON bodies and results (`web::json<T>`), Problem Details, and a `created` result with
  a `Location` field.
- Routes that overlap by design (a fallback beside a specific route): a compile error.
- A field predicate's comparisons other than exact (`header`) and media type
  (`content_type`).

## Verification

- `web_test`: matching, precedence and fall-through, capture syntax and conversion,
  escapes (borrowed, decoded, invalid, no room), the catch-all, 404, 405 and `Allow`,
  HEAD, method case, target forms (22 cases).
- `web_bind_test`: each binding, query defaults and refusals, the arena's rewind,
  results, response overflow, lambdas, controllers, nested groups, derived tables, a
  handler's throw and `on_failure` (16 cases).
- `web_predicates_test`: each predicate and its refusal, priority over 405,
  negotiation, split Accept, no field loop without field predicates (15 cases).
- `web_refused_0` to `web_refused_14`: a valid table compiles, and one table per
  conflict kind and pattern error fails with its diagnostic.
- `web_match_fuzz`: the router against a reference matcher on 17 routes; 300 s, 13.1
  million runs, clean.
- `web_footprint`, `web_footprint_unused`, `web_footprint_absent`: the example links
  nothing outside web's closure, no predicate code when the table has none, and no static
  initializer of its own; `http`'s example holds nothing of web.
- `web_bench_smoke` checks the generated and hand-written dispatchers agree on every
  request.
- Mutations: `tests/mutations.json`.

## Benchmarks

Measured with `web_bench` against a hand-written dispatcher of the same 12 routes (the
research probe's), 32 requests in turn: matches, 404s, 405s, 415, 406 and a 400.

BENCH_TABLE

Code size of the two dispatchers, everything but the handlers and the helpers both call
(`benchmarks/dispatch_size.py BINARY`):

| Compiler, preset | Generated | Hand-written | Ratio |
|---|---|---|---|
| Clang 20 `-O2` (linux-clang `web_bench`) | 7,450 B, 19 functions | 3,747 B, 3 functions | 1.99 |
| GCC 14 `-O2` (one unity file of the same sources) | 9,142 B, 14 functions | 3,443 B, 5 functions | 2.66 |

The generated side does more than the hand-written one: it reads every predicate field
in one generic pass and tracks repeats (1,440 B with Clang), reads Accept across repeated
fields, builds `Allow` from the refused routes' methods, and counts each refusal.

Compile time and code size against the number of routes
(`benchmarks/compile_time.py OUTDIR`: four route shapes under distinct first literals,
`-O2 -c`, best of three; the table a derived struct), 2026-12-14, Intel Core i7-4810MQ,
1-minute load COMPILE_LOAD:

COMPILE_TABLE
