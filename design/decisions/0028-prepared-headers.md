# 0028: Prepared header representation

- Status: accepted (by the owner, 2026-12-08)
- Date: 2026-12-08
- Phase: 7
- Governs: `examples/hosted-http-client/`, `libraries/net/http/`, `libraries/net/http2/`,
  `libraries/net/web/`, `libraries/net/qpack/`, `libraries/net/http3/`,
  `showcases/hello-web.md`

## Context
Phase 7 asks for prepared header sets (fields validated and serialized once into a byte
image, sent by copying it or used as the send buffer itself, fully `constexpr`), prepared
requests and responses (a start line bundled with a prepared set, extendable per message
with dynamic fields without re-validating the prepared part), and buffering that sends
the head with the first content write.

Today (`libraries/net/http/include/vtr/http/server.hpp`) a response holds up to
`max_extra = 8` extra fields as `string_view` pairs, each validated on `add_field` and
serialized into a 512-byte head on every response. The server writes the status line,
`Content-Type`, framing (`Content-Length` or chunked) and `Connection` itself.

## Alternatives
- A. A byte image with a little metadata: `prepared_fields<N>` holds the serialized
  `Name: value\r\n` lines in a `std::array<char, N>`, built by a `consteval` function
  from field literals (an invalid field is a compile error) or at run time into caller
  storage (an invalid field is an error result). Sending is one `memcpy` of the image,
  or the image itself as a send segment when it is in static storage.
- B. A structured set (names and values kept apart, serialized per message). Allows
  lookup and replacement, but serialization is per message: no gain over today.
- C. Pre-encoded HPACK/QPACK as well. Out of scope until HTTP/2 and HTTP/3 (phase 11);
  a later record may add an encoding per protocol beside the HTTP/1.1 image.

## Decision
A.

- `http::prepared_fields<N>`: `std::array<char, N>` of serialized lines plus a
  `prepared_view` (pointer, length, field count, and flags saying which fields the set
  contains). Built by `consteval http::prepare({{"Server", "vtr"}, {"Cache-Control",
  "no-store"}})`; `N` is computed, so a compile-time set is exactly a static byte array.
  `http::prepare_into(fields, std::span<char> out)` builds a `prepared_view` at run time
  (values known only at start-up), returning an error for an invalid field or a short
  buffer.
- Validation is the same as `add_field` (RFC 9110 5.1 token names, no CR, LF or NUL in
  values) plus: a prepared set may not contain the fields the connection owns
  (`Content-Length`, `Transfer-Encoding`, `Connection`, `Host` in a response,
  `Date` when the server adds one): refused at compile time or with an error.
- `http::prepared_response`: a status code and reason plus a `prepared_view`; its image is
  the whole status line and fields (`HTTP/1.1 200 OK\r\n...`), so the head is one copy
  followed by the framing fields and any dynamic ones. `http::prepared_request` (client):
  method, target and a `prepared_view` (with `Host` allowed there).
- Per message: a response or request takes one prepared object and then `add_field` for
  dynamic fields (validated per message as today); the prepared part is not re-checked.
- Sending: copied into the head buffer. Used as a send segment without a copy only when
  the image is in static storage and the stream takes a borrowed segment; the buffer
  model (decision 0012) has no lease over static memory today, so that path is built
  with this item and measured against the copy (the benchmark item) before it is the
  default.

## Consequences
- Easier: a fixed set of response fields costs one `memcpy` per response; invalid
  literals fail the build; the client gets prepared requests (`GET` with a per-request
  `Authorization` appended) from the same type.
- Harder: two ways to set fields (prepared and dynamic); the image cannot be edited, so a
  changed value means a new prepared set.
- Pay-for-use: a composition that never prepares fields pays nothing (templates and
  `consteval` only); one that does pays the image's bytes in `.rodata`.
- Revisit in phase 11 for HPACK/QPACK images.

## Evidence
- `server.hpp` on 2026-12-08: per-response validation and serialization of up to eight
  extra fields into a 512-byte head.
