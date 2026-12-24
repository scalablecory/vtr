# 0125: HTTP/3 and QPACK: components, stream mapping, table policy

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 11
- Governs: `design/decisions/0125-http3-qpack.md`, `libraries/net/field-coding/`,
  `libraries/net/http2/`, `libraries/net/quic/`, `libraries/net/qpack/`,
  `libraries/net/http3/`, `tools/interop/fetch-qifs.sh`, `platforms/web-host/`,
  `examples/hello-web/`, `tests/hello-minimal/`

## Context

Phase 11 asks for HTTP/3 (RFC 9114) with QPACK (RFC 9204) once phase 11b's verdict is in
(decision 0119). Hello-web serves HTTP/1.1, HTTP/2 and HTTP/3 from one route table
(decision 0108 items 13 to 17): HTTP/3 reuses `http`'s handler kinds and request and
response types as `http2` does, and is written with the buffered and awaited kinds from
the start (item 16). The transport is `quic` (decision 0063): a sans-I/O connection whose
streams are calls (`open_stream`, `read`, `write`, `reset_stream`, `stop_sending`) and
whose changes are events (`poll_event`). Decision 0124 binds every new structure:
resources grow from the page provider, only configured protocol limits bound work,
exhaustion is answered at once, and no new compile-time size is added. The owner's
directions on bodies hold: bodies stream with flow control as back-pressure, and are
buffered whole only when the handler asks.

QPACK shares two things with HPACK and little else: the prefix integer (RFC 7541 5.1,
which RFC 9204 4.1.1 reuses with prefixes from 3 to 8 bits) and the Huffman code (RFC 7541
5.2 and Appendix B, RFC 9204 4.1.2). Its static table (99 entries), its dynamic table
(absolute indices, a capacity the decoder grants by setting, entries pinned while
unacknowledged sections reference them), its instruction streams and its blocked streams
are its own. Decision 0048's alternative C anticipated this split.

## Alternatives

Components:
- **A. Three components.** `field-coding` (prefix integers, string literals and the
  Huffman code, nothing else), which `http2`'s HPACK and `qpack` both use; `qpack`
  (tables, encoder, decoder, instructions; depends on `field-coding` and `core` only); and
  `http3` (frames, the stream mapping, the server; depends on `qpack`, `quic`, `http` and
  `arena`). Each builds, tests and fuzzes alone; a standalone `qpack` carries no HTTP/2
  and no HTTP library.
- B. `qpack` depending on `http2` for HPACK's primitives: a standalone `qpack` and an
  HTTP/3-only image would carry `http2`'s dependency graph, and check-deps would have to
  allow it.
- C. QPACK inside `http3`: QPACK is testable without QUIC (the offline interop corpus),
  and the encoder is useful to a future client and to prepared images on its own.

Riding QUIC:
- **A. A sans-I/O `http3::connection` over a borrowed `quic::connection`.** It opens its
  three unidirectional streams (control 0x00, QPACK encoder 0x02, QPACK decoder 0x03)
  once the handshake completes, reads every stream the peer opens, and turns QUIC events
  into HTTP/3 events; writes go straight into the QUIC streams, whose send rings and
  credit are the back-pressure. The caller polls it as it polls the QUIC connection.
- B. Stream adapters (`io::byte_stream` over each QUIC stream) and an HTTP/1.1-style
  coroutine per stream: a frame and a timer per stream, and the control and QPACK streams
  would need coroutines of their own.

Dynamic tables:
- **A. Both directions use the dynamic table, sized at run time.** The decoder's
  capacity is a configuration value (advertised as SETTINGS_QPACK_MAX_TABLE_CAPACITY;
  0 refuses every insertion), its storage taken from the connection's memory when the
  connection starts; blocked streams up to a configured count
  (SETTINGS_QPACK_BLOCKED_STREAMS). The encoder uses at most the smaller of the peer's
  capacity and its own configured one, blocks at most the peer's blocked-stream count of
  streams, and evicts only entries no unacknowledged section references.
- B. Static table and literals only (both capacities 0): simplest and never blocked, but
  every response repeats its fields in full, and a decoder that refuses insertion still
  has to parse instructions to refuse them.

## Decision

- **1. Components.** `field-coding` (`libraries/net/field-coding`, `vtr::field-coding`,
  `<vtr/field_coding/...>`, namespace `vtr::field_coding`): RFC 7541's prefix integers,
  string literals with an N-bit length prefix and the Huffman code both ways, constexpr
  where encoding is (for prepared images), the decoder compiled once. `http2`'s HPACK
  calls it; HPACK's tables, decoder and encoder stay in `http2`. This amends decision
  0048's component note (alternative C, now taken for the primitives only). `qpack`
  (`libraries/net/qpack`) and `http3` (`libraries/net/http3`) as in alternative A.
  check-deps: `qpack` depends on neither `http` nor `http2`; `http3` on no executor,
  `uring`, socket, TCP or `http2`, and on TLS only through `quic` (it takes a
  `quic::connection` the composition drives).
- **2. QPACK is sans-I/O over caller storage.** The dynamic table is a byte ring and an
  entry ring in spans the caller gives (`qpack::dynamic_table`); the decoder decodes a
  field section into caller spans of names, values and field lines, and reports a section
  whose Required Insert Count is ahead of its table as `blocked` without consuming it.
  Encoder-stream instructions are fed in whole (the caller keeps a partial instruction and
  feeds it again with more bytes: `decoder::on_encoder_stream` returns what it consumed).
  The decoder queues nothing: Section Acknowledgment, Stream Cancellation and Insert Count
  Increment are written by functions the caller calls when it has a stream's ack or
  cancellation owed (`http3` keeps a flag per stream). The encoder tracks unacknowledged
  sections in a caller span; when it is full the encoder writes the section with static
  references and literals only (always possible, never blocked). Errors are the codes
  RFC 9204 6 names: QPACK_DECOMPRESSION_FAILED, QPACK_ENCODER_STREAM_ERROR,
  QPACK_DECODER_STREAM_ERROR, values the caller closes the connection with.
- **3. Table policy.** As alternative A above. The encoder inserts a field when its entry
  fits in a quarter of the capacity and the eviction it needs touches no pinned entry,
  references a new or unacknowledged entry only while the stream may block, and otherwise
  writes a literal with a static name reference where one exists. Names marked never
  indexed (`indexing::never`, the HPACK meaning) are literals with the N bit set.
- **4. Streams.** The server opens control, encoder and decoder streams after the
  handshake and writes SETTINGS first on control (SETTINGS_MAX_FIELD_SECTION_SIZE,
  SETTINGS_QPACK_MAX_TABLE_CAPACITY, SETTINGS_QPACK_BLOCKED_STREAMS). Peer streams by
  type: control, encoder and decoder at most once each (a second is
  H3_STREAM_CREATION_ERROR, closing one is H3_CLOSED_CRITICAL_STREAM); a push stream from
  a client is H3_STREAM_CREATION_ERROR; an unknown or reserved type is read no further
  and answered STOP_SENDING H3_STREAM_CREATION_ERROR (RFC 9114 6.2.3). Client-initiated
  bidirectional streams are requests.
- **5. Frames.** DATA, HEADERS, SETTINGS, GOAWAY, MAX_PUSH_ID, CANCEL_PUSH and
  PUSH_PROMISE are parsed with RFC 9114 7's placement rules (H3_FRAME_UNEXPECTED for a
  frame on the wrong stream or out of order, H3_MISSING_SETTINGS, H3_SETTINGS_ERROR for a
  duplicate or HTTP/2 setting, H3_FRAME_ERROR for a bad length). HTTP/2's frame types that
  HTTP/3 reserves are H3_FRAME_UNEXPECTED; unknown and reserved types are skipped. A frame
  is consumed as it arrives: DATA's payload is handed on in pieces (never reassembled), a
  HEADERS payload is gathered in the stream's memory up to four times the configured
  field-section limit. The limit counts decoded fields (RFC 9114 4.2.2), and an encoded
  section can be larger than what it decodes to only through literals that Huffman coding
  lengthens (at most 30 bits per octet, under four times). A payload over four times the
  limit is read and dropped unparsed, as item 7's oversized section.
- **6. Push is not offered.** The server never sends PUSH_PROMISE; MAX_PUSH_ID is
  checked (never decreasing, else H3_ID_ERROR) and otherwise ignored; CANCEL_PUSH names a
  push never promised, H3_ID_ERROR (RFC 9114 7.2.3); PUSH_PROMISE from a client is
  H3_FRAME_UNEXPECTED (RFC 9114 7.2.5).
- **7. Requests into `http`'s types.** A request's field section is decoded into its
  stream's `alloc::arena` (over the composition's `alloc::arena_memory`, as `http2`'s
  server) as an `http::request_head` with `version_major = 3`; the pseudo-field and field
  checks are RFC 9114 4.1.2, 4.2 and 4.3.1 (the same rules `http2`'s `detail/fields.hpp`
  applies, mirrored until extracted), a failure being H3_MESSAGE_ERROR on the stream. A
  field section over SETTINGS_MAX_FIELD_SECTION_SIZE (ours) is read and dropped, its QPACK
  state cancelled, and answered 431 (RFC 9114 4.2.2). A response is encoded by QPACK into
  one HEADERS frame, the body as DATA frames, trailers not sent. Until `web::h3` exists,
  `http3::connection::respond` takes a status, a span of `http::field`s and a body span;
  `http::response` comes with `web::h3` (item 8).
- **8. Handler kinds.** The same handler object serves every version (decision 0108 item
  13). In this cut the server runs the buffered kind (`void(const http::request&,
  http::response&)`) with the body gathered into the request's arena up to
  `limits.max_body` (413 past it), the handler asking for the whole body by being of that
  kind. The awaited kind (decision 0108 item 16), the streaming and pulling kinds, with
  `web::h3{}`, are the next unit of work: a plan sub-item, not offered until then. Once
  they came, the pulled kinds (pulling, streaming, mixed) are offered at the request's
  head (`http3::config::offer_heads`) and read the body as it arrives through
  `server_connection::read_body`, QUIC's stream credit extended only by what they read;
  the buffered and awaited kinds keep the gathered body (2026-12-22).
- **9. Pay-for-use.** An image that names neither `qpack` nor `http3` links none of
  either; `field-coding` is code HPACK already had (moved, not grown). Footprint gates:
  `http3_footprint` on the example, and the HTTP/1.1 and HTTP/2 examples forbid
  `vtr::http3::` and `vtr::qpack::`.
- **10. Resources.** Stream records, header buffers and tables come from the connection's
  `alloc::arena_memory` as they are needed; there is no stream table of fixed size (the
  number of request streams is QUIC's `max_streams_bidi`, a run-time setting). Memory
  refused for a request's head is a 503 on that stream; refused for the connection's
  tables at start, the connection closes with H3_INTERNAL_ERROR before it serves.
- **11. Deferred.** The client; prepared QPACK images (decision 0028's open sub-item);
  RFC 9218 priorities (PRIORITY_UPDATE is an unknown frame type here and skipped); the
  extended CONNECT, datagrams (RFC 9297) and WebTransport; trailers in responses.
- **12. External evidence.** The QPACK offline-interop corpus (github.com/qpackers/qifs,
  MIT, commit da52cd936b3e34dac7ac12aa8066fc57676af106): a development input, never linked
  into a library. The NetBSD and draft-example QIFs with every encoder's outputs of them,
  and the error files, are vendored as test data with the licence
  (`libraries/net/qpack/tests/qifs/`); the whole corpus runs when
  `tools/interop/fetch-qifs.sh` has installed it at `~/.local/opt/qifs` (the commit
  checked). Each encoded file is decoded with the table capacity and blocked-stream count
  its name gives, and compared with its QIF; each QIF is encoded by our encoder and
  decoded again. h3spec and real peers (curl, aioquic) come with `web::h3{}`.

## Consequences

- Easier: one request type and one handler object across three versions; QPACK testable
  byte for byte without QUIC; the decoder's memory is the capacity it advertises.
- Harder: the sans-I/O connection's caller must poll it after every QUIC event; a
  blocked section holds its encoded bytes until the inserts it needs arrive (bounded by
  the blocked-stream setting times the field-section limit).
- Costs accepted: a connection with the dynamic table on holds its capacity in both
  directions (4096 octets each by default) plus entry records.
- Revisit when the awaited kind lands (the handler task's frame per stream), or when the
  QUIC stream rings grow at run time (decision 0124 item 5 lists QUIC's storage beside
  HTTP/2's).

## Evidence

- RFC 9114 and RFC 9204 texts (rfc-editor.org, 2026-12-22); the static table in
  `qpack` was generated from RFC 9204's XML source (table 4), not typed.
- `quic::connection`'s stream API and events (`libraries/net/quic/include/vtr/quic/connection.hpp`).
- The qifs repository's README and LICENSE.md, read 2026-12-22.

## Amendment 1 (2026-12-23): trailers both ways

Status: proposed. Items 7 and 11 change: trailers are no longer dropped or deferred, and
they take `http`'s shape, the one HTTP/1.1 and HTTP/2 serve, with no new `web::` API.
- A request's trailer section is checked as a head's regular fields are (RFC 9114 4.2; a
  pseudo-header field in it is malformed, 4.3: H3_MESSAGE_ERROR), held to our
  SETTINGS_MAX_FIELD_SECTION_SIZE (431 before the request is offered, a claimed request's
  stream reset with H3_EXCESSIVE_LOAD), and copied into the stream's arena as the
  `http::request_head`'s trailers: `http::request::trailers()` for the gathered kinds, a
  pulled body's reader's `trailers()` once the body ended.
- A response's trailers: `server_connection::respond_trailers` ends a response in steps
  with a HEADERS frame of them (no :status; pseudo-header, connection-specific and
  framing fields dropped); the streaming kind's `add_trailer` (as `http`'s response
  stream: four inline, then the response's `http::response_more`) sends them at finish.
  A response without content drops them, as HTTP/1.1 does for a body that is not chunked.
- Not offered: trailers on a buffered or awaited response, which `http::response` has in
  no version.

Alternative: a trailer API on `http::response` for every version (it would grow every
buffered response's object and every server's reply path for a feature the streaming kind
already carries).
