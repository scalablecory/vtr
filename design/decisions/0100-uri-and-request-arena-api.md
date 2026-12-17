# 0100: The URI library and the request arena's typed API

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-14
- Phase: 12d
- Governs: `libraries/net/uri/`, `libraries/core/allocators/`, `libraries/net/http/`,
  `libraries/net/http2/`, `libraries/net/web/`

## Context
Phase 12d's `web` routes on the request's path and query and binds decoded captures and
the request's arena into handlers (`research/web-minimal-api.md`, "Binding"). Two
prerequisites came before its routing core. First, nothing in the tree parsed URIs or
percent-decoded: `http` checks a target's characters and extracts an absolute-form's
authority, nothing more. Second, the per-request arena of `http` and `http2` (phase 13h)
gave a handler only `arena_ref::allocate(n, align)` returning `void*`, left a handler
almost no room in the default source (the head and trailer budgets plus 64 bytes), had no
mark and rewind for a router's rejected attempts, gave a streaming handler no way to keep
the arena, and its tests' failing arena source was written twice.

## Alternatives
- **URI errors.** Throw a `vtr::failure` kind, or return values. A URI comes from a peer
  at line rate (decision 0096 item 4.3), so values; an arena too small for a result is the
  caller's sizing, also a value, so the caller chooses 500 rather than a throw it must
  catch.
- **Decoding storage.** A caller buffer, a fixed scratch, or the caller's arena. An arena
  needs no worst-case buffer, and text without an escape can be borrowed, so the common
  segment allocates nothing.
- **Mark and rewind with destructors.** Run the destructors of objects made after the
  mark (a destructor list in the arena: a pointer per object and a walk at rewind), or
  forbid such objects. Requests hold views, numbers and small aggregates; a list costs
  every arena a field and every `make` a link.
- **Room for handlers.** A field of `http::limits`, of `server_config`, or a template
  argument of `default_arenas`. Both servers' configs hold an `http::limits`, and both
  default sources are sized from it.
- **A streaming handler's take.** Take at once and keep an `arena_ref` for the trailers
  (a handler that gives the arena back early would have trailers written into a returned
  arena), or take at the body's end (one pointer in the body reader).
- **`web::arena`.** A reference to the connection's `owned_arena` (the handler could move
  or release it), or a non-copyable, non-movable object over an `arena_ref`, made where
  the router binds it.

## Decision
- **1. uri**: a portable library `libraries/net/uri` (RFC 3986, RFC 9112 3.2) that
  allocates nothing of its own: parsers borrow, and decoding, resolution and
  normalization write into an `alloc::arena_ref` the caller passes. Every outcome is a
  value (`std::optional`, or `std::expected` over `uri::outcome`); nothing throws.
- **2. Split before decoding**: segments split on the raw '/', query parameters on the
  raw '&' and '=', then each piece is decoded once; an encoded delimiter is data.
- **3. Unambiguous results**: a resolved or normalized path that begins with "//" and has
  no authority gets "/." in front, so every result parses back to its components.
- **4. Typed allocation**: `make<T>(args...)`, `make_array<T>(n)` and `copy(text)` on
  every arena handle (`arena_ref`, `owned_arena`, `arena_handle`, `span_arena`), each
  nullptr or empty when the arena is full. They take only trivially destructible types
  (a `static_assert`): an arena runs no destructor, at rewind or release.
- **5. Mark and rewind through `arena_ref`**: `mark()` and `rewind(mark)` reach the arena
  behind any handle; an arena that cannot rewind (the concurrent `arena<>`) gives a mark
  that rewinds nothing (`rewind` returns false). Rewinding frees what was made after the
  mark; item 4 makes that safe, and views into it must not be kept.
- **6. Handler room**: `http::limits::handler_room` (default 1024 bytes), added to both
  default sources' arena size. At the default limits the block stays in the default
  pool's 14 KiB class for `http`.
- **7. Streaming take**: `body_reader::take_arena(out)` moves the request's arena into
  `out` when the body ends, after its trailers were parsed into it (at once when it has
  ended). A body that fails, or a handler that returns or throws before the end, takes
  nothing; the connection gives the arena back after its catch, as before.
- **8. `web::arena`**: `alloc::arena_handle`, a non-copyable, non-movable object over an
  `arena_ref`, which the router makes in its own frame for the request and binds by
  reference. `web` aliases it when it exists.
- **9. The failing source**: `vtr/allocators/testing/arenas.hpp` (`failing_arena`,
  `test_arenas`) is the one arena source that counts loans and fails the k-th allocation,
  for every test of a per-request arena.

## Decision (amendment, 2026-12-14): what decoded text may hold, and target refusals
After the adversarial review of `uri` (`plan/reviews/2026-12-14-uri.md`).
- **10. Refused by default in what `web` binds**: a catch-all with a "." or ".." segment,
  raw or decoded from "%2E" (400): a catch-all is where a static-file handler takes its
  path, and an intermediary applying RFC 3986 5.2.4 to the raw path leaves "%2E%2E"
  alone, so it would see another path than the handler. A text capture that is "." or
  "..", or decodes to hold '/' (400), as the catch-all already refuses "%2F" (item 2
  keeps an encoded delimiter as data inside `uri`; `web` binds it only to a type that
  asks). A decoded control byte (0x00 to 0x1F, 0x7F) in a text capture, a catch-all
  (400) or a text query value (does not convert: the default, or 400 when required):
  handlers pass captures to C APIs, file systems and fields. Refused rather than removed
  or normalized: one pass over text already in hand, the arena untouched, and no second
  meaning of a path. Opt-in: a `from_text` type declaring `static constexpr bool
  any_bytes = true` (`web::takes_any_bytes`) receives the decoded bytes unchecked; a
  catch-all binds only `std::string_view`, so it has no opt-in (a handler that needs
  such a path reads the target from `const http::request&`). Other bytes, non-ASCII
  included, stay data.
- **11. Literals and escapes**: a literal matches a segment byte for byte, or through
  escapes of unreserved characters only (`uri::decodes_to` with `escapes::unreserved`);
  "%3B" never matches ';' (RFC 3986 2.2, 6.2.2.2: not equivalent). Query names keep
  form-decoding (`escapes::all`).
- **12. Request targets**: `uri::parse_target` refuses what RFC 9110 refuses of the
  target's syntax: CONNECT with an empty host or port (9.3.6), and an http or https
  absolute-form without a host (4.2.1, 4.2.2). A port's range and userinfo in an http
  URI stay the caller's. `request_target` recomposes itself (`size`, `write`), since
  authority-form's `ref` is not a reference to recompose.
- **13. The router's input**: the router checks no origin-form target's characters
  again; it states that its caller refused bytes outside visible ASCII (`http` and
  `http2` do), and item 10's control-byte check of a capture or catch-all runs only when
  the path holds an escape.

## Decision (amendment, 2026-12-14, proposed): empty segments and '\' in what `web` binds
After the adversarial review of `web` (`plan/reviews/2026-12-14-web.md`, its catch-all
finding). Item 10's refusals kept "." and ".." out of a catch-all, but `/files//etc/passwd`
bound `/etc/passwd`: no dot segment, yet a join that takes an absolute right side for the
whole path (`std::filesystem::path`'s `operator/`) replaces the root.
- **14. Empty segments and '\'**: a catch-all that begins with '/' or holds "//" (an empty
  segment before a '/'; a trailing '/' stays a directory's) is 400. A '\', raw or from
  "%5C", in a catch-all or a text capture is 400 by default: a raw '\' is outside RFC 3986's
  `pchar` anyway, and Windows-style joins split on it, so "..\\x" would climb out of a
  directory there though it is one segment to the router. A `from_text` type that takes
  any bytes (item 10) receives it. A query value's '\' stays data: it is not a path.
  Refused, not normalized, for item 10's reasons.

## Replaced in part by decision 0114
Decision 0114 (one arena type) replaces items 4, 5, 8 and 9. Typed allocation, marks and
rewind are members of the one concrete `alloc::arena` (`libraries/core/arena`); the
handles item 4 names, `arena_ref` (item 5), `arena_handle` (item 8, `web::arena` is
`alloc::arena`) and `testing/arenas.hpp` (item 9; tests use the arena's
`testing::test_memory`) are removed. Item 1's `arena_ref` parameters are
`alloc::arena&`.

## Consequences
- A router decodes into the request's arena and rewinds a rejected route's decoding; a
  handler keeps typed objects there without casts, and a streaming handler can keep its
  head and trailers past the request.
- An object with a destructor cannot be made in an arena through these calls; a caller
  that needs one manages it outside.
- Revisit item 6's default when the router's decoded captures are measured, and item 5
  when an arena source lends concurrent arenas to requests.

## Evidence
- RFC 3986 5.4.1 and 5.4.2's examples, every one, and Go's `net/url`
  `resolveReferenceTests` (fetched 2026-12-14), in `uri_resolve_test`.
- `plan/self-reviews/2026-12-13-13h-caller-arenas.md`, sections 5 and 8: the gaps this
  record closes.
