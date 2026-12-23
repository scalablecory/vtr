# 0101: The web router's routing core: tables as types, precedence and refusals

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-14
- Phase: 12d
- Governs: `libraries/net/web/`, `examples/web-app/`, `platforms/web-host/`

## Context
Phase 12d's `web` puts a typed router over `http`'s plain handler. The owner set its
shape (2026-12-13): route tables are types, dispatched by generated code that can match a
hand-written router; literals take precedence over captures; routes differing only by
Accept form a negotiated group; every other overlap is a compile error.
`research/web-minimal-api.md` (section 4) designs it, and its probes
(`research/web-minimal-api/route_gen.hpp`, `route_trie_probe.cpp`, `scale.py`) measured
a first generator. That generator rescanned every route at every node: at 200 routes it
compiled in 18.6 s (GCC) and 31.4 s (Clang), and with GCC it was 10 to 20% slower than
hand-written code. The research leaves open the capture types' spelling, the rule for
routes that overlap in more than one segment, the tie-break in negotiation, how the
router meets `http`'s handler boundary (decision 0096), and the router's own type.
Decision 0100 gives the request arena and the URI functions the router builds on.

## Alternatives
- **Capture types.** (a) Annotated in the pattern (`{id:u32}`), checked against the
  handler: two places to say one thing. (b) Taken from the handler's parameter: one
  place; the pattern is plain `{id}`. Chosen: (b).
- **Overlap.** (a) The research's rule: any two routes whose segments pairwise overlap are
  an error, except literal against capture in one position. It refuses
  `/{id}/{name}` beside `/5/x`, which a hand-written router serves without doubt. (b)
  Dominance: two overlapping routes are allowed when one is at least as specific at every
  position and more specific at one; an error when each is more specific somewhere
  (crossing), or when captures of different kinds take the same segment. Chosen: (b).
- **Dispatch.** (a) The probe's node functions on (depth, route mask), each rescanning
  the routes. (b) A trie built once by constant evaluation into arrays (nodes, edges,
  route ids), the node functions instantiated on the node index. Chosen: (b).
- **The router's type.** (a) The table itself is the handler and holds a pointer to the
  state. (b) A separate `web::router<Table, State...>` holding references to each state
  object and the counters. Chosen: (b): the table stays a pure type, usable for
  compile-time checks and route counts.
- **Handler failures.** (a) The router catches and answers 500. (b) The router adds no
  `try`; `http`'s handler boundary catches, and calls the router's `on_failure`.
  Chosen: (b), as decision 0096 item 19 places the boundary in `http`.

## Decision
- **1. Tables are types**: `web::routes<Items...>` and `web::group<Prefix, Items...>`
  hold `web::route<Method, Path, Handler, Predicates...>` (aliases `get`, `post`, `put`,
  `patch`, `delete_`, `head`, `options`) and nest; a group's prefix joins its routes'
  paths at compile time. A struct derived from either is a table too, and a named table
  keeps the router's symbol names short (item 9). The handler is a function pointer, a
  member-function pointer (called on the state object of its class) or a captureless
  lambda.
- **2. Patterns**: segments separated by '/', each a literal, a capture `{name}`, or, last
  only, a catch-all `{name...}` that binds the rest of the path (a `std::string_view`).
  A capture's kind comes from its handler parameter: unsigned digits (an unsigned
  integer or a `from_text` type), signed digits, a boolean, or text (`std::string_view`).
  An empty segment, a capture count that differs from the parameters, a misplaced
  catch-all or a repeated predicate name is a compile error.
- **3. Precedence**: at each segment the trie tries its literals, then its captures in
  kind order (unsigned, signed, boolean, text), then a catch-all. A request the first
  candidate's subtree refuses falls through to the next. A segment matches a capture
  only with the kind's syntax; a value that has the syntax but does not convert (an
  overflow) is 400 once the route is chosen.
- **4. Overlap**: two routes with the same method conflict unless a predicate pair
  excludes them (one kind and name, different values; accepts aside), their segment
  counts differ with no catch-all, a position is disjoint, or one is more specific at
  some position and the other at none. A conflict is a compile error naming both routes,
  one message per kind: the same requests with nothing to tell them apart; captures of
  different kinds that take one segment; each route more specific somewhere (crossing).
  Routes that differ only in their accepts' types are a negotiated group.
- **5. Predicates**: `header` (exact first value; 404 or its own status), `content_type`
  (the media type without case or parameters; 415), `accepts` (negotiated; 406), `host`
  (without case or port; 404) and `query_is` (the first parameter as it decodes; 404).
  The fields and query parameters any predicate tests are read in one pass before
  matching; a table with none compiles no loop.
- **6. Negotiation**: per RFC 9110 12.5.1, the weight of each offered type is that of
  the most specific range that matches it; the highest weight wins, the first declared
  among equals; none acceptable is 406. A repeated Accept is read as one list.
- **7. Refusals**: a target neither origin- nor absolute-form (with an authority) is 400;
  when no route takes the request, the first refusing predicate's status, else 405 with
  `Allow` (built in the request's arena; HEAD wherever GET is), else 404. A binding that
  fails (bad escape, overflow, a required query) is 400 and an arena too small for a
  decoded value is 500; both rewind what the route's bindings decoded. HEAD runs the GET
  route unless a HEAD route is beside it.
- **8. Errors**: rejections are values (decision 0096 item 4: a client chooses how
  often). The router throws nothing of its own and has no `try`; a handler's throw passes
  to `http`'s boundary, which calls `router::on_failure(head, thrown)` (noexcept): it
  counts the failure and records the route the router had chosen.
- **9. Generated dispatch**: the trie is one constexpr array of nodes and edges; node
  functions are instantiated on the node index and call the sink with the chosen route's
  index, where the plain router binds and calls the handler. A sink for an awaited
  handler kind would build the task there and await it from one site. Constant
  evaluation compares literals and methods by an FNV-1a hash first, as both compilers
  count each character a string comparison reads against their step limits.
- **10. Amendment: the server-level answers** (proposed, 2026-12-14). Before item 7's
  refusals, and whatever the target: a method no route names and no standard defines
  (RFC 9110 9.3's eight, RFC 5789's PATCH; compared with case) is 501 (RFC 9110 15.6.2),
  so a route naming a custom method still routes it. `OPTIONS *` (RFC 9110 9.3.7, RFC 9112
  3.2.4) is 200 with `Allow` listing every method of the table (HEAD with GET) and no
  content; "*" with another method stays 400. Each is counted (`not_implemented`,
  `server_options`). An absolute-form target is split by `uri::split_absolute_target`:
  the whole target checked as `uri::parse_target` checks it (no leniency on input), its
  path and query only kept, as the router never uses the host; the image keeps none of
  `uri::parse` or `uri::parse_authority` (a footprint gate forbids both in
  `web_app_uefi`). A state object
  that is a `web::wall_clock` (`std::int64_t unix_time() const`) gives the router a
  `unix_time()` member, the first such state's, so `http` sends Date; a table without one
  has no such member and no clock code. The application's handler in front of the router
  had done the 501 and the clock itself.

## Consequences
- A table of 200 routes compiles in 11 to 14 s (README, "Benchmarks"); the image tables
  vtr builds hold under 30.
- The generated dispatcher is slower and larger than the hand-written one in
  `web_bench` (README, "Benchmarks": 1.16 times its instructions, about twice its code):
  it checks repeated fields, splits Accept across fields, builds `Allow` from every
  refused route and counts each outcome, which the hand-written twin does not.
- Revisit if annotated captures are wanted for OpenAPI, or if a table needs a route to
  overlap another by design (a fallback): then an explicit order is a new predicate.

## Evidence
`libraries/net/web/tests/` (the refused tables, one per conflict kind, are
`web_refused_0` to `_15`); the README's benchmark and compile-time tables, with the
machine and load; `web_match_fuzz` against a reference matcher.
