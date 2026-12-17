# uri

Status: experimental (0.1.0). Decision 0100.

Names: target `vtr::uri`, include `<vtr/uri/...>`, namespace `vtr::uri`.

URI references as RFC 3986 defines them: parsing, percent-decoding, normalization and
resolution, for HTTP's request targets and for any other scheme. It is freestanding and
allocates nothing of its own: what it parses borrows from the text, and what it writes
goes into the caller's arena. It is not the WHATWG URL standard (no IDNA, no lenient
browser parsing) and does no I/O.

- Parsing of a URI-reference against RFC 3986's whole grammar, escapes included, into
  scheme, authority, path, query and fragment, telling absent from empty.
- The authority's userinfo, host and port, every host kind: IPv4, IPv6 (every
  alternative of the ABNF), IPvFuture and registered names.
- HTTP's four request-target forms by method (RFC 9112 3.2), and a light split of an
  absolute-form target into the path and query an origin server routes by.
- Percent-decoding that refuses invalid escapes, borrows text with none, and decodes the
  rest in one exactly sized arena allocation; comparison while decoding.
- A path's segments and a query's form-encoded parameters, split before decoding.
- Dot-segment removal, strict reference resolution and syntax-based normalization
  (case, percent-encoding, dot segments; http's and https's empty path and default port).

API: `vtr/uri/uri.hpp` (`parse`, `parse_authority`, `parse_target`, `reference`,
`split_absolute_target`, `origin_parts`),
`vtr/uri/percent.hpp` (`decode`, `decodes_to`, `escapes`, `path_segments`, `query_params`),
`vtr/uri/normalize.hpp` (`remove_dot_segments`, `resolve`, `normalize`).

```cpp
const auto t = uri::parse_target(rq.target(), rq.method()); // nullopt: answer 400
for (std::string_view raw : uri::path_segments(t->ref.path)) {
  const auto seg = uri::decode(raw, arena); // borrowed unless it holds an escape
  if (!seg) // outcome::invalid_escape: 400; outcome::no_room: 500
    return;
}
const auto page = uri::query_params(t->ref.query).find("page");
```

Example: `examples/uri_example.cpp` (a target split, decoded, queried and normalized).

Standards: RFC 3986 (STD 66, January 2005); RFC 9112 3.2 (request-target); the WHATWG URL
standard's application/x-www-form-urlencoded parsing for query parameters.

Untrusted input: URI references and request targets from peers; fuzzed by `uri_fuzz`.
Footprint gate: `uri_footprint`.

## Files
- `include/vtr/uri/uri.hpp`: `outcome`, `reference`, `authority`, `request_target`, the
  parsers and recomposition.
- `include/vtr/uri/percent.hpp`: decoding, `path_segments`, `query_params`.
- `include/vtr/uri/normalize.hpp`: `remove_dot_segments`, `resolve`, `normalize`.
- `include/vtr/uri/detail/chars.hpp`: the character-class table of RFC 3986's grammar.
- `src/uri.cpp`: the reference, authority, host and target parsers.
- `src/percent.cpp`: decoding and comparison.
- `src/normalize.cpp`: dot-segment removal, resolution and normalization.

## Ownership, cancellation, allocation

Every view the parsers and iterators return borrows from the text given, which must
outlive it. `decode`, `resolve` and `normalize` write into the `alloc::arena&` the caller
passes (`vtr::arena`, decision 0114), one allocation each, and the result lives until that
arena is released or rewound to before it: `decode` exactly the decoded size (nothing when
the text needs no decoding, or holds an invalid escape), `resolve` at most
`base.size() + ref.size() + 3` bytes, `normalize` at most `text.size() + 3`. Nothing else
allocates, and nothing suspends.

### Errors

Nothing throws, and every function is `noexcept`. A text that does not match the grammar
is `std::nullopt` (the parsers) or `outcome::malformed`; an invalid escape is
`outcome::invalid_escape`: both are input a peer sends as often as it likes (decision 0096
item 4.3). An arena whose memory refuses the result is `outcome::no_room`, with nothing
written: the arena is the caller's, over the caller's memory, so the caller decides what
it means (a server's 500). There is no conversion boundary.

## Limits and frames

No fixed limit: the sizes are the input's. No coroutines.

## Known hazards

- A decoded segment or value may hold any byte, NUL and '/' included (`%00`, `%2F`):
  split before decoding, as `path_segments` and `query_params` do, and treat what comes
  out as data (`web` refuses such bytes in what it binds, decision 0100 item 10).
- `decodes_to` compares every escape as its byte unless `escapes::unreserved` is asked
  for: a literal matched against a path segment takes that mode, as "%3B" and ';' are
  not equivalent (RFC 3986 2.2, 6.2.2.2).
- `parse_target` leaves a port's range and userinfo in an http URI to the caller; for
  authority-form, `ref` recomposes as "//" and the target: recompose with
  `request_target::write`.
- `split_absolute_target` takes exactly what `parse_target` takes as absolute-form with
  an authority but gives only the path and query: anything that uses the host parses the
  target with `parse_target`.
- `normalize` decodes `%2E` before removing dot segments (RFC 3986 6.2.2's order), so
  "/a/%2E%2E/b" normalizes to "/b". A router that matches the raw path instead sees the
  segment "%2E%2E".

## Not supported

- IPv6 zone identifiers (RFC 6874, `[fe80::1%25en0]`): refused as malformed, as RFC 3986
  defines no zone.
- Internationalized names (IRIs, RFC 3987; IDNA): non-ASCII bytes are refused unless
  percent-encoded.
- Scheme-based normalization (6.2.3) beyond http and https; protocol-based (6.2.4).
- Encoding (the reverse of decoding): no caller needs it yet.

## Verification

- `uri_test`: the grammar's classes at their edges and refusals, every host kind and IPv6
  alternative, the request-target forms (CONNECT's and http's empty hosts and ports
  refused, every form recomposed), `split_absolute_target` against `parse_target` on what
  both take and refuse, IP literals included, decoding (borrowed, exact allocation, invalid escape,
  no room, in place, `escapes::unreserved`), segments and query parameters.
- `uri_resolve_test`: every example of RFC 3986 5.4.1 (23) and 5.4.2 (19), the 53 other
  entries of Go's `net/url` `resolveReferenceTests` (all pass, no deviation), 5.2.4's
  dot-segment examples, 6.2.2's normalization example and 6.2.3's http rules.
- `uri_fuzz`: properties over every entry point, `query_params`, `find` and
  `port_number` included (recomposition of a reference and of each target form is the
  input; an http target has a host; `split_absolute_target` takes exactly what
  `parse_target` takes; `is_ipv6` agrees with a second implementation of the grammar
  written side by side of the "::"; both `decodes_to` modes agree with `decode`; the
  parameters rebuild the query; normalize is idempotent and its result parses; a
  resolution parses; no dot segment survives; every allocation is a heap run of exactly
  its size, so a write past it is out of bounds, and normalize's and resolve's results
  stay within their documented bounds). Seeds reach every target form, 5.2.4's
  rootless rules, malformed IP literals and an out-of-range port.
- Mutations: `tests/mutations.json`.

## Benchmarks

`uri_bench`, 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned),
linux-clang (clang 20, optimized), under the measurement lock on a quiet machine
(1-minute load 0.77 to 1.08, no other work), `tools/bench/collect.py --runs 5
uri_bench`, fastest median of five:

| Benchmark | ns/op |
|---|---|
| parse a 53-byte origin-form target | 41.0 |
| iterate and decode a target's 5 segments, no escapes | 50.6 |
| iterate and decode 3 segments, 2 escaped | 96.4 |
| find the third of three query parameters | 77.3 |
| parse a 69-byte absolute URI with every component | 111.8 |
| normalize a 69-byte absolute URI | 343.4 |
| resolve `../../g` against RFC 3986's base | 159.4 |

Over `alloc::arena&` (decision 0114) in place of allocators' erased arena reference, by
instruction count (`tools/perf/insn.py uri_bench --filter CASE --base`, linux-clang,
10,000 iterations, 2026-12-17): decoding 3 segments, 2 escaped, 1,092.1 (from 1,055.1),
normalize 3,409.2 (from 3,312.3), resolve 1,515.2 (from 1,453.2). The allocation is now
inline in `decode` (746 instructions with it, against 745 plus 54 through the reference's
erased call); each case also made and released an `alloc::arena` over its room per
operation (its constructor 32, `release` 60), where the span arena's was three stores. The
cases now make one arena over the room and rewind it after each operation (`rewind`, 53),
as a router rewinds a rejected route (2026-12-17, against 98ffd4cf, the per-operation
arena): decoding 5 segments 544.1 (from 583.1), 3 segments, 2 escaped, 1,053.1 (from
1,092.1; 1,055.1 through the reference), normalize 3,342.2 (from 3,409.2; 3,312.3),
resolve 1,464.2 (from 1,515.2; 1,453.2). An arena made and released per operation costs
about 57 with `release()`'s short path for a room held alone (constructor 28, release
about 29, from `http_bench`'s pipelined case), against 53 for the rewind. The ns/op above
were taken over a span arena (allocators', since removed).
