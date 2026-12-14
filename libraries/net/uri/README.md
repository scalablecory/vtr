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
- HTTP's four request-target forms by method (RFC 9112 3.2).
- Percent-decoding that refuses invalid escapes, borrows text with none, and decodes the
  rest in one exactly sized arena allocation; comparison while decoding.
- A path's segments and a query's form-encoded parameters, split before decoding.
- Dot-segment removal, strict reference resolution and syntax-based normalization
  (case, percent-encoding, dot segments; http's and https's empty path and default port).

API: `vtr/uri/uri.hpp` (`parse`, `parse_authority`, `parse_target`, `reference`),
`vtr/uri/percent.hpp` (`decode`, `decodes_to`, `path_segments`, `query_params`),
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
outlive it. `decode`, `resolve` and `normalize` write into the `alloc::arena_ref` the
caller passes, one allocation each, and the result lives as long as that arena: `decode`
exactly the decoded size (nothing when the text needs no decoding, or holds an invalid
escape), `resolve` at most `base.size() + ref.size() + 3` bytes, `normalize` at most
`text.size() + 3`. Nothing else allocates, and nothing suspends.

### Errors

Nothing throws, and every function is `noexcept`. A text that does not match the grammar
is `std::nullopt` (the parsers) or `outcome::malformed`; an invalid escape is
`outcome::invalid_escape`: both are input a peer sends as often as it likes (decision
0096 item 4.3). An arena that cannot hold a result is `outcome::no_room`, with nothing
written: the arena is the caller's, sized by the caller, so the caller decides what it
means (a server's 500). There is no conversion boundary.

## Limits and frames

No fixed limit: the sizes are the input's. No coroutines.

## Known hazards

- A decoded segment or value may hold any byte, NUL and '/' included (`%00`, `%2F`):
  split before decoding, as `path_segments` and `query_params` do, and treat what comes
  out as data.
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
  alternative, the request-target forms, decoding (borrowed, exact allocation, invalid
  escape, no room, in place), segments and query parameters.
- `uri_resolve_test`: every example of RFC 3986 5.4.1 (23) and 5.4.2 (19), the 53 other
  entries of Go's `net/url` `resolveReferenceTests` (all pass, no deviation), 5.2.4's
  dot-segment examples, 6.2.2's normalization example and 6.2.3's http rules.
- `uri_fuzz`: properties over every entry point (recomposition is the input; normalize
  is idempotent and its result parses; a resolution parses; no dot segment survives).
- Mutations: `tests/mutations.json`.

## Benchmarks

Not yet measured on a quiet machine.
