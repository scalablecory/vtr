# uri

Status: experimental (0.1.0). Decisions 0100 and 0255.

Names: target `vtr::uri`, include `<vtr/uri/...>`, namespace `vtr::uri`.

Web addresses (RFC 3986's URI references) taken apart, put together, compared and
explained: for links, forms and redirects, for HTTP's request targets, and for any other
scheme. One header, `vtr/uri/text.hpp`, gives `std::string`s; without it the library is
freestanding and allocates nothing of its own: what it parses borrows from the text, and
what it writes goes into the caller's arena. It is not the WHATWG URL standard (no IDNA,
no lenient browser parsing) and does no I/O. [USAGE.md](USAGE.md) shows it in use.

- `site`: the program's own address, checked once; `within` gives a link that a stranger
  wrote as a whole address on that site, or refuses it. `resolve_same_origin` is the same
  for one link, `same_origin` for two addresses. Held to a table of what a browser does.
- `with_query` and `with_path` put names and values into an address, encoded; `encode`
  does one, for a path, a query or a form. `with_host` exchanges the server, and
  `without_fragment` leaves out the "#place".
- `form`: a form's or query's values by name, decoded.
- `explain` says for a person what is wrong with an address, without repeating a name and
  password in it; `find_mistake` gives the place.
- `follow_redirect`: where a web client goes after a server's redirect, never from https to
  http, and whether a password may follow it there.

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

API: `vtr/uri/text.hpp` (`site`, `with_host`, `with_query`, `with_path`, `form`,
`explain`, and `encode`, `decode`, `resolve`, `normalize`, `resolve_same_origin` as
`std::string`s), which includes the rest: `vtr/uri/uri.hpp` (`parse`, `parse_authority`,
`parse_target`, `without_fragment`, `reference`, `split_absolute_target`, `origin_parts`),
`vtr/uri/origin.hpp` (`same_origin`, `resolve_same_origin`, `stays_on`, `usual_port`),
`vtr/uri/encode.hpp` (`encode`, `encoded_size`, `encode_into`), `vtr/uri/percent.hpp`
(`decode`, `decodes_to`, `escapes`, `path_segments`, `query_params`),
`vtr/uri/normalize.hpp` (`remove_dot_segments`, `resolve`, `normalize`),
`vtr/uri/mistake.hpp` (`find_mistake`, `describe`). On its own: `vtr/uri/redirect.hpp`
(`follow_redirect`), for who writes a web client.

```cpp
const std::string login = uri::with_query("https://shop.example/login", {{"next", page}});

const uri::site home("https://shop.example/"); // once; throws when it is misspelled
const uri::form sent(query);
const auto next = home.within(sent.text("next").value_or(""));
redirect(next.value_or(home.address())); // never the link itself
```

Examples: `examples/uri_first.cpp` (where a link goes), `examples/uri_links.cpp` (the
pages of its own site that a page links to), `examples/uri_login.cpp` (a form read, and a
redirect kept on the site), `examples/uri_files.cpp` (a request's path to a file).

Standards: RFC 3986 (STD 66, January 2005); RFC 6454 4 and 5 (origins); RFC 9112 3.2
(request-target); the WHATWG URL standard's application/x-www-form-urlencoded parsing for
query parameters, and its serializer for a form (`plus::space`).

Untrusted input: URI references and request targets from peers; fuzzed by `uri_fuzz`.
Footprint gate: `uri_footprint`.

## Files
- `include/vtr/uri/uri.hpp`: `outcome`, `reference`, `authority`, `request_target`, the
  parsers and recomposition.
- `include/vtr/uri/percent.hpp`: decoding, `path_segments`, `query_params`.
- `include/vtr/uri/normalize.hpp`: `remove_dot_segments`, `resolve`, `normalize`.
- `include/vtr/uri/encode.hpp`: percent-encoding, into an arena or a buffer.
- `include/vtr/uri/origin.hpp`: `same_origin`, `resolve_same_origin`, `stays_on`,
  `usual_port`.
- `include/vtr/uri/mistake.hpp`: `find_mistake`, the place where `parse` stops.
- `include/vtr/uri/redirect.hpp`: `follow_redirect`, a client's next address.
- `include/vtr/uri/text.hpp`: the calls that give a `std::string`, `form` and `explain`.
- `include/vtr/uri/detail/text_impl.hpp`: their bodies.
- `include/vtr/uri/detail/chars.hpp`: the character-class table of RFC 3986's grammar.
- `src/uri.cpp`: the reference, authority, host and target parsers.
- `src/percent.cpp`: decoding and comparison.
- `src/normalize.cpp`: dot-segment removal, resolution and normalization.
- `src/encode.cpp`: percent-encoding and the form serializer.
- `src/origin.cpp`: origins, and a reference's host, port and userinfo.
- `src/mistake.cpp`: the search for the leftmost fault.
- `src/redirect.cpp`: the rules of a redirect.

## Ownership, cancellation, allocation

Every view the parsers and iterators return borrows from the text given, which must
outlive it. `decode`, `resolve` and `normalize` write into the `alloc::arena&` the caller
passes (`vtr::arena`, decision 0114), one allocation each, and the result lives until that
arena is released or rewound to before it: `decode` exactly the decoded size (nothing when
the text needs no decoding, or holds an invalid escape), `resolve` at most
`base.size() + ref.size() + 3` bytes, `normalize` at most `text.size() + 3`.
`resolve_same_origin` takes two pieces, at most `2 * (home.size() + link.size()) + 9`
bytes, `follow_redirect` two, at most `2 * (from.size() + location.size()) + 6`, and
`encode` exactly the encoded size, nothing for a text that needs no encoding.
The calls of `text.hpp` allocate their `std::string` from the heap. Nothing else
allocates, and nothing suspends.

### Errors

Only `text.hpp` throws: `std::bad_alloc` from each call when the heap is full, and
`malformed_data` (`malformed`) from `with_query` and `with_path` for an address that is
none, which is the program's own, not the stranger's; and `invalid_argument` from
`with_path` for a name that no path can hold ("", "." and ".."). A `site` throws
`invalid_argument` with a `site_error` for an address on which no link could stay.
`with_host` throws `malformed_data` for an address that is none or names no server, and
`invalid_argument` for a host that is none. After a throw nothing has changed. Every other
function is `noexcept`, and what a stranger wrote is always answered with a value. A text
that does not match the grammar is `std::nullopt` (the parsers) or `outcome::malformed`;
an invalid escape is `outcome::invalid_escape`: both are input a peer sends as often as it
likes (decision 0096 item 4.3). An arena whose memory refuses the result is
`outcome::no_room`, with nothing written, but that `resolve_same_origin` may have taken
the first of its two pieces: rewind. The arena is the caller's, over the caller's memory,
so the caller decides what it means (a server's 500). There is no conversion boundary.

## Limits and frames

No fixed limit: the sizes are the input's. `explain` repeats at most 40 bytes of an
address, and cuts there. No coroutines.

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
- A browser finds a host where RFC 3986 has none: `parse` takes "https:/a.example" and
  "https:a.example" as a path (`parse_target` refuses both), and a browser goes to
  a.example, unless the page that has the link is itself an https one. For a redirect take
  `resolve_same_origin`, and send what it returns, never the link that it was asked about.
- `same_origin` says no for two spellings of one host that only a browser knows for one
  ("127.1" and "127.0.0.1", "[::1]" and "[0:0:0:0:0:0:0:1]"). Its yes holds for a browser
  too.
- `same_origin` does not look at a name and password in front of a host;
  `resolve_same_origin` refuses a link that has them.
- `host` is only checked for its characters and comes as written: "127.1" and "2130706433"
  are names here and 127.0.0.1 to a browser, "ex%61mple.com" is not decoded, and an IPv6
  address keeps its brackets. `normalize` takes a whole reference: given a host alone, it
  reads a path and returns it with its capitals.

## Not supported

- IPv6 zone identifiers (RFC 6874, `[fe80::1%25en0]`): refused as malformed, as RFC 3986
  defines no zone.
- Internationalized names (IRIs, RFC 3987; IDNA): non-ASCII bytes are refused unless
  percent-encoded.
- Scheme-based normalization (6.2.3) beyond http and https; protocol-based (6.2.4).
- An address built from a `reference`: `reference::write` joins parts that are already
  escaped, and checks none of them. `with_query` and `with_path` encode what they add, and
  `with_host` checks it. No call exchanges the scheme or the port alone.
- Public suffixes: whether two hosts belong to one owner (`a.example.co.uk` and
  `b.example.co.uk`) is not asked, only whether the origin is the same.

## Verification

What each test covers is in [tests/README.md](tests/README.md).

- The grammar at its edges, every host kind and request-target form: `uri_test`.
- Every example of RFC 3986 5.4.1, 5.4.2 and 5.2.4, and Go's `net/url` table of 53 more
  resolutions, with no deviation: `uri_resolve_test`.
- Links and origins against a table of what a browser does with each: `uri_origin_test`;
  the table against a real browser, where there is one: `uri_browser_test`.
- A redirect to every kind of address, also those that are refused: `uri_redirect_test`.
- Encoding, `site`, `with_host`, `with_query`, `with_path`, `form`, and `explain` with
  names and passwords that it must not repeat: `uri_text_test`.
- Properties over every entry point (what is recomposed is the input, normalizing twice is
  normalizing once, two readings of IPv6 agree), each allocation of exactly its size:
  `uri_fuzz`.
- The guide's examples: `uri_first_runs`, `uri_links_runs`, `uri_login_runs`,
  `uri_files_runs`.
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

These were taken over a span arena, since removed. Over one `alloc::arena` that each
operation rewinds, by instruction count (`tools/perf/insn.py uri_bench --filter CASE`,
linux-clang, 10,000 iterations, 2026-12-17): decoding 5 segments 544.1, 3 segments, 2
escaped, 1,053.1, normalize 3,342.2, resolve 1,464.2 (the last three within 1% of the span
arena's). The rewind is 53 of these; an arena made and released for each operation is
about 57.
