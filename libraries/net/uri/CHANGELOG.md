# Changelog: uri

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Changed (decision 0295): an arena that cannot hold a result ends the program.
  `outcome::no_room` and `redirect_refusal::no_room` are gone, and `encode` into an arena
  returns a `std::string_view`. The guide's `uri_files` has an arena that grows.
- `site` checks a program's own address once and throws for a misspelled one, saying what is
  wrong; `site::within` keeps a link on it. `with_host` exchanges an address's server, and
  leaves the old port, name and password behind. `without_fragment` leaves out the
  "#place". The guide and its examples use them.
- The usage guide's first program, `uri_first`, takes the links that you paste, in place
  of some that are written in it. It says nothing about one that a terminal may have cut.
- `follow_redirect` (`vtr/uri/redirect.hpp`, decision 0261): the address that a server's
  Location means to a client, without I/O. Only http and https, never from https to http,
  without a name and password, with the old address's fragment when the new one has none,
  and whether the origin is still the same. Nothing else includes the header.
  Usage guide unchanged: whoever fetches pages uses `web::client`, which calls it.
- Addresses put together, and links kept on a site (decision 0255): `resolve_same_origin`,
  `same_origin`, `encode`, `find_mistake`, and in `vtr/uri/text.hpp` `with_query`,
  `with_path` (from a list in braces or a `std::span`), `form`, `explain` and the arena
  calls as `std::string`s; `reference::host`,
  `port` and `userinfo`. `resolve` and `normalize` are as they were. The usage guide is
  written around them. Known hazards (README): "`same_origin` says no for two spellings of
  one host that only a browser knows for one", "`same_origin` does not look at a name and
  password in front of a host".
- A usage guide, `USAGE.md`, with four programs that a test runs: `uri_first`,
  `uri_links`, `uri_login` and `uri_files`, which replace `uri_example`. Known hazards
  (README): "A browser finds a host where RFC 3986 has none", "`host` is only checked for
  its characters and comes as written".
- `uri_bench` makes one arena per case and rewinds it after each operation, so a case
  counts the decoding, not an arena made and released. The tests' rooms are
  `alloc::testing::room_for` (`vtr/arena/testing/room.hpp`).
- `decode`, `resolve` and `normalize` take `alloc::arena&` (`vtr::arena`, decision 0114
  item 4), the one arena type, in place of `alloc::arena_ref`: the allocation is the
  arena's inline bump, with no erased call. `uri` depends on `arena` in place of
  `allocators`. `uri_fuzz` gives each allocation a heap run of its exact size.
- First version: RFC 3986 parsing of URI references into their five components, the
  authority's parts with every host kind (IPv4, IPv6 by the ABNF, IPvFuture, reg-name),
  HTTP's request-target forms (RFC 9112 3.2), recomposition; percent-decoding that
  refuses invalid escapes and borrows text without one; path segments and form-encoded
  query parameters split before decoding; dot-segment removal, strict reference
  resolution and syntax-based normalization (with http's and https's scheme-based
  rules), each writing into the caller's arena. Every outcome is a value
  (`uri::outcome`). Tested against every example of RFC 3986 5.4 and Go's
  `net/url` resolution table; fuzzed by `uri_fuzz`; benchmarked by `uri_bench`.
- `split_absolute_target` and `origin_parts`: an absolute-form target's path and query
  for a server that routes by them, taking exactly what `parse_target` takes and linking
  none of `parse` or `parse_authority` (`web`'s router uses it). Tested against
  `parse_target` in `uri_test` and differentially in `uri_fuzz`. `is_ipv6` is one pass
  over the address (it was the two sides of the "::" split and parsed apart), about 1 KB
  less code; `uri_fuzz` checks it against the two-sided form.
- `parse_target` refuses CONNECT with an empty host or port (RFC 9110 9.3.6) and an
  http or https target without a host (RFC 9110 4.2.1, 4.2.2). `request_target::size`
  and `write` recompose every form (authority-form's `ref` would give "//" and the
  target). `decodes_to` takes `escapes::unreserved`, under which an escape of any byte
  but an unreserved character matches nothing (RFC 3986 2.2, 6.2.2.2). `uri_fuzz` calls
  `query_params`, `find` and `port_number`, and has seeds for every target form.
