# http2

Status: experimental (0.1.0). Decision 0048.

Names: target `vtr::http2`, include `<vtr/http2/...>`, namespace `vtr::http2`.

HTTP/2 (RFC 9113) with HPACK (RFC 7541) and extensible priorities (RFC 9218), server and
client, cleartext with prior knowledge (RFC 9113 3.3, "h2c"). HTTP/2 over TLS waits for
ALPN from the TLS library. Like `http`, it depends only on `http` (for its field type,
handler types and prepared-set rules), `field-coding` (HPACK's integers, string literals
and Huffman code, which QPACK shares: decision 0125), `core`, `coro`, `time`, `buffer`,
`pools`, `charconv` and the `async-io` concepts: no executor, TCP, `uring`, TLS or
platform code. An application that serves only HTTP/1.1 links none of it, and one that
serves only HTTP/2 links no HTTP/1.1 parser (the footprint gates below).

- `vtr/http2/hpack.hpp` (`src/hpack.cpp`): the static table, a dynamic table in caller storage (a FIFO byte region compacted in place,
  entries addressed through a ring of slots), the decoder and the encoder. The decoder
  never allocates and does bounded work per octet; a list over its limit is decoded (the
  table must stay in step) but not stored, and reported. The encoder lowercases names,
  announces table size changes (the smallest since the last block, then the final, 6.3)
  and uses a dynamic table only when given one.
- `vtr/http2/frame.hpp`: frame types, flags, error codes, settings, and writers for the
  control frames.
- `vtr/http2/priority.hpp`: `parse_priority` reads urgency and incremental from a
  Structured Fields Dictionary (RFC 8941), for the Priority field and PRIORITY_UPDATE.
- `vtr/http2/connection.hpp` (`src/connection.cpp`: construction, stream table, errors;
  `src/connection_receive.cpp`: framing and frames; `src/connection_pieces.cpp`: frames
  longer than the input; `src/connection_headers.cpp`: field blocks and their checks;
  `src/connection_send.cpp`: output): the sans-I/O connection for either role over
  `connection_storage<MaxStreams, DecoderTable, EncoderTable, MaxBlock, MaxList,
  MaxFields>`. `receive()` consumes whole frames, or a frame longer than a full input in
  pieces (`in_full`), and returns at most one event (headers,
  data, reset, stream error, GOAWAY, connection error); `write_control()` writes what the
  protocol owes (SETTINGS and their acknowledgements, PING answers, WINDOW_UPDATE,
  RST_STREAM, GOAWAY); `write_headers`, `write_request` and `write_data` write a stream's
  frames, `next_stream()` picks the stream to send on by RFC 9218 (lowest urgency first;
  within one, non-incremental streams by ID and incremental ones round robin, the two
  kinds alternating). Every request and response is validated (RFC 9113 8.1.1, 8.2, 8.3:
  pseudo fields, lowercase tokens, connection-specific fields, TE, Content-Length against
  DATA, Host against :authority) and Cookie crumbs are joined (8.2.3). RFC 7540 priority
  signals are parsed and ignored (5.3.2); SETTINGS_NO_RFC7540_PRIORITIES is sent as 1.
- `vtr/http2/prepared.hpp`: prepared header sets for HTTP/2 (the HTTP/1.1 form is
  decision 0028): `prepare`, `prepare_response<Status>` and `prepare_request_fields` build
  an HPACK image at compile time from the same captureless lambda as `http::prepare`,
  each field a static index or a literal without indexing, so the image is valid at any
  table state; `prepare_into` does it at run time. `prepared_head<H>` is the HPACK image
  of an `http::head_type`: a response using `http::prepared_head<H>` whose handler lists
  `H` (`prepared_heads`) goes out as it, `:status` included (`head_pairs`, `block_for`);
  an unlisted one is encoded field by field. Refused, at compile time or with an
  error: what HTTP/1.1 sets refuse plus the connection-specific fields of 8.2.2 and
  values with leading or trailing whitespace.
- `vtr/http2/server.hpp`: `serve` (accept loop, at most `max_connections`) and
  `serve_connection` over any `io::byte_stream` and `io::timer_service`, calling the
  buffered HTTP/1.1 handler type,
  `void operator()(const http::request&, http::response&)`, or its awaited kind (an
  `http::awaited_result`, decision 0102), on each request's END_STREAM: the same handler
  object serves both protocols. A handler that asks for the peer (`http::peer_handler`) is
  called with its address, as HTTP/1.1's is, and a streaming one with
  `stream(head, body, out, peer)` (`http::peer_streaming_handler`) likewise. An awaited
  handler runs as a child task per stream, at most SETTINGS_MAX_CONCURRENT_STREAMS at
  once, stopped when its stream is reset, the connection ends or the server stops
  (decision 0108 item 16). Two kinds read the request body as its DATA arrives, their
  handler started at the request's HEADERS: http's streaming kind,
  `task<void> stream(head, body, out)`, through `server_connection::body_reader` and
  `response_stream` (the shapes of `http::connection`'s, so one handler serves both
  versions), and a pulling awaited handler (`http::pulling_handler`) through
  `request::streamed_body()`. A mixed handler (`http::mixed_handler`, decision 0117
  item 1) is asked `streams(head)` at each request's HEADERS: a request it claims runs as
  the streaming kind's, the others as the awaited (or pulling) kind's;
  `response_stream::stop()` is requested at the stream's reset, the connection's end and
  the server's stop. The stream's receive window reopens only for what the handler has
  read, so a slow reader holds its own sender back while the connection's other streams go
  on. A throw from any kind is answered 500, or by the handler's `failure_response`, and
  the connection goes on (decision 0096 item 19). A handler's `always_fields()`
  (`http::fielded_handler`) adds the host's fields (Alt-Svc) to every response (decision
  0108 item 17); one with `alt_svc()` (`http2::alt_svc_handler`) has its value sent once
  per connection in an ALTSVC frame on stream 0 (RFC 7838 4), for the origin `https://`
  and the first request's `:authority` (lower case, port 443 dropped). A handler with
  `response_written(std::uint32_t)` is told each stream once its last frame has been
  written to the transport (and with `stream_started(std::uint32_t)`, each call's stream
  before it), so an event log can end a request when its answer is queued; a handler
  without them compiles to the same code. The handler's
  response is an `http2::response`, which also takes an HPACK prepared set. Each request's
  head (method, path, authority, fields) and trailers are copied into its stream's
  `alloc::arena` over the composition's `alloc::arena_memory` (as `http`'s server: one of
  the connection's own, pages from the heap, when none is given), which the handler
  allocates from and may take. Requests are answered 413 (body over `limits.max_body`),
  431 (fields over `max_header_list_size`), 500 (an invalid status, or response fields
  over 4096 octets) or 503 (no response buffer, or the arena's memory refused the head or
  the trailers) without ending the connection.
- `vtr/http2/client.hpp`: `http2::client`, one connection, `exchange()` sending a batch of
  requests multiplexed (as many at once as the server's SETTINGS_MAX_CONCURRENT_STREAMS
  allows) and collecting the responses into caller storage: each body into its storage,
  its fields and trailers into its arena (`client_response::arena`), with the order it
  completed in among them (`client_response::order`); a request the server refused or did
  not process (REFUSED_STREAM, above its GOAWAY) is reported `refused`, so the caller may
  retry it.

Untrusted input: frames, field blocks and bodies from peers in either role, fuzzed by its own targets (`http2_connection_fuzz`, `http2_hpack_fuzz`)
Footprint gate: `http2_footprint`, `http2_only_footprint`, `http1_only_footprint`

## Files

- `include/vtr/http2/frame.hpp`: frame header, types, flags, error codes and settings, and
  writers for the control frames a connection sends.
- `include/vtr/http2/hpack.hpp`: HPACK: the static and dynamic tables, `decoder` and
  `encoder` (integers, literals and Huffman are `field-coding`'s).
- `include/vtr/http2/priority.hpp`: `priority` and `parse_priority` (RFC 9218 urgency
  and incremental, a Structured Fields Dictionary).
- `include/vtr/http2/prepared.hpp`: `prepare`, `prepare_request_fields` and
  `prepare_response`: field sets validated and HPACK-encoded once.
- `include/vtr/http2/connection.hpp`: `connection`, the sans-I/O state machine for either
  role over `connection_storage`, with its `config`, `stats` and events.
- `include/vtr/http2/client.hpp`: `client`, which multiplexes a batch of requests over an
  `io::byte_stream` and an `io::timer_service`.
- `include/vtr/http2/server.hpp`: `serve`, `serve_connection` and `server_connection`,
  the server over a byte stream with http's buffered, awaited and streaming handler kinds.
- `include/vtr/http2/detail/server_impl.hpp`: the server's template bodies: the
  connection loop and the stream events (a body past its buffer gathered into the
  stream's arena).
- `include/vtr/http2/detail/server_answer.hpp`: the answer: the response head (its
  fields, a list past the stack's table in the response's own memory), the body queued
  and written as DATA with the buffers past the response buffer, and the stream's end.
- `include/vtr/http2/detail/server_tasks.hpp`: the handler kinds that run as tasks: their
  end, the loop's wake, and the answer for an ended one.
- `include/vtr/http2/detail/server_stream.hpp`: pulled bodies: `body_reader`,
  `response_stream`, and the loop's side (DATA stored for the reader, parked when it does
  not fit, the writer's pieces taken and sent).
- `include/vtr/http2/detail/fields.hpp`: the field checks applied to field sections
  received and sent.
- `src/connection.cpp`: construction, the stream table and errors.
- `src/connection_receive.cpp`: input: the preface, framing and every frame type but the
  field blocks.
- `src/connection_pieces.cpp`: a frame longer than a full input, taken in pieces
  (`receive`'s `in_full`).
- `src/connection_headers.cpp`: HEADERS and CONTINUATION, decoding and the request,
  response and trailer checks.
- `src/connection_send.cpp`: output: owed control frames, field blocks, DATA within the
  windows, resets, GOAWAY and the choice of the next stream.
- `src/hpack.cpp`: HPACK decoding, the dynamic table and the encoder.

## Ownership, cancellation, allocation
The connection core allocates nothing. It works in its `connection_storage` (in the
connection object: in the server's per-connection coroutine frame, in the client object)
and on the caller's buffers: DATA payloads and decoded fields in an event are borrowed
from the input and the decode buffer until the next `receive()`. The server copies each
request's head out of the event into its stream's arena when its HEADERS arrive (with a
body or without), and the trailers when they arrive, taking pages from the arena memory as
they need them; the pages go back once the response's HEADERS are written, unless the
handler took them (`http::request::take_arena(into)`). The server reads whether a request
is HEAD when its HEADERS arrive and nothing of the head after a take, which may be into a
local the handler lets go: a handler that throws after one gives `on_failure` and
`failure_response` an empty head, and a pulling handler that takes before its body's end
gets no trailers (they would go into the head it freed). No arena has a ceiling:
`max_header_list_size` bounds a head (a list is counted with 32 octets per field, an
entry's size), and a refusal of the memory is a 503 (`server_stats::arena_refusals`). The
client copies each response's fields and trailers into the caller's arena
(`client_response::arena`, an `alloc::arena*`); one whose memory refuses them, or none for
a response with fields, fails the response as `too_large` and resets the stream, never
truncating. The server takes its buffers from `conn_pool`, which it may share with
HTTP/1.1: an input buffer for the connection's life, an output buffer while it has
something to write (given back before a read that finds nothing to send), and one per
request with a body, for the body, until its handler returns (at most
`max_request_buffers` per connection, 4 by default; more are refused with REFUSED_STREAM
and counted in `refused_no_buffer`); the most one connection held is
`server_stats::buffers_peak`. A buffer need not hold a frame: the input takes
`connection::min_full_input` octets (64), the output `response_room` plus 64, and a frame
longer than the input buffer is taken in pieces (`connection::receive`'s `in_full`); one
too small closes the connection, counted in `no_buffer`. A dry pool is out of memory,
answered at once and never waited out (decision 0124): a new connection that finds no pair
closes, giving back what it took (`no_buffer`); a request that finds no output buffer
closes its connection (`no_buffer`); one that finds none for its body is refused with
REFUSED_STREAM (`refused_no_buffer`), and a pulled body's DATA that finds none fails the
body, answered 503 before the response's head (`refused_no_buffer`). It takes one
`resp_pool` buffer per response until its last DATA frame is written. A handler's
`forward()`ed body is sent from the retained buffer and released after. Every read and
write has a deadline (`read_timeout` while streams are open, `idle_timeout` otherwise,
`write_timeout`), always armed (decision 0093), except that a read has no deadline while
an awaited handler runs (the peer is waiting for its answer, not idle). A request still
arriving when `request_timeout` (none by default) passes bounds every read too, and is
answered 408 (`request_timeouts`). Stopping the
server sends GOAWAY(NO_ERROR): open streams finish, new ones are refused, and the
connection closes when none is left.

### Pulled bodies
A streaming or pulling handler's body goes through at most `body_buffers` (4) `conn_pool`
buffers per stream, plus one while the reader still holds the front of the first: the
stream's receive window advertised is at most four input buffers' worth (SETTINGS), the
connection's window is given back as DATA arrives, and a stream's only as the handler
reads, so a handler that stops reading holds those buffers and its sender, nothing more.
DATA that does not fit the stream's buffers (a peer using the default 65,535-octet window
before it acknowledged a smaller one) is parked in the input buffer, counted in
`server_stats::parked`: nothing more is read from the connection until it is stored, and
after `read_timeout` its stream is reset with CANCEL (`parked_resets`). A body over
`limits.max_body` fails the reader (`invalid_argument`) and is answered 413 when the
response has not started; a body that stops arriving for `read_timeout` fails it
(`timed_out`, 408); a reset stream fails it (`connection_reset`) and drops the response.
A streaming response is copied into `resp_pool` buffers, one in flight at a time: a
write returns once the connection has taken the buffer before it. Its head goes out with
the first piece or flush, with content-length only when the handler declared one or
finished before flushing. The handler's task frame is from `alloc::default_pool` as an
awaited one's, its body_reader and response_stream in it.

An awaited handler's task frame comes from `alloc::default_pool`, not from the request's
arena: the handler may take the arena and give it back while its task still runs. No
frame is a 503 (`server_stats::no_frame`). The task holds its stream's slot, its request
buffer and its response buffer until it ends. A reset stream's task is stopped and its
answer dropped when it ends; until then the slot stays held, and a new stream past the
slots is refused with REFUSED_STREAM (RFC 9113 8.7, counted in `refused_no_slot`). The
connection ends only after every task has ended, so no task outlives what it borrows.

`serve()`'s connection task takes its frame from the `frames` given (`alloc::default_pool`
when none). A refused one (decision 0124) closes that connection at once, before its
SETTINGS, counted in `frame_refusals`, and the loop serves the next; a frame the
connection needs later being refused ends it the same way. The task takes the accepted
stream by reference and moves it in before its first suspension (`http::spawner`).

### Errors
The handler boundary (decision 0096 item 19) is the server's one catch: a buffered
handler's call and an awaited handler's `co_await`. A throw there counts in
`handler_failures`, calls the handler's `on_failure(head, what)` if it has one, discards
the response's status, fields and body, and answers 500, or what
`failure_response(head, what, response)` sets; the connection and its other streams go on.
A buffered or awaited response is always unsent when its handler throws, so no stream
needs RST_STREAM for it; a streaming handler that throws before its head is answered the
same way (what `failure_response` writes goes into a response buffer, taken after what the
handler wrote and did not hand on went back, and is sent with a content-length; a bare 500
when no buffer is free, the answer forwards a body or the handler had called `abort()`),
and after it its stream is reset with INTERNAL_ERROR (as `response_stream::abort()` does),
so the client never takes a cut body for a whole one. Frame and field errors from the peer
stay values (connection and stream errors of RFC 9113 5.4): a peer sends them at line
rate.

## Limits and frames
Every limit is a template argument or a config value; the defaults:
- `connection_storage<>`: 100 streams (advertised as SETTINGS_MAX_CONCURRENT_STREAMS), a
  4096-octet decoder table, no encoder table, 16384 octets of field block (HEADERS and
  CONTINUATION together; more is COMPRESSION_ERROR, counted in `oversized_blocks`), 16384
  octets of decoded list (also SETTINGS_MAX_HEADER_LIST_SIZE) and 100 fields. About 54 KiB.
- `config`: 65535-octet stream windows, 1 MiB connection window, 16384-octet frames,
  32 CONTINUATION frames per block, a reset budget of 200 peer resets of unfinished
  streams (one earned back per stream answered in full), 1000 control frames without
  progress, 4 PING and 4 SETTINGS answers owed, 16 RST_STREAM frames owed; each past its
  bound ends the connection with ENHANCE_YOUR_CALM and a count in `stats`.
- Frames: one coroutine per server connection (`serve_connection`), plus the frames of
  `write_all` per flush; the client's `exchange` and `close` likewise.
- Each config has a `valid()` saying what it refuses (`config::valid`: settings outside
  RFC 9113 6.5.2's ranges, a connection window under 65,535, empty budgets;
  `server_config::valid` and `client_config::valid`: also timeouts and the accept backoff
  that are not positive, a negative `request_timeout`, no request buffers). An invalid
  one is refused where it is used: a `connection` starts failed and writes nothing,
  `serve()` returns at once, a server connection closes its stream at once
  (`server_stats::invalid_config`), and `client::exchange` sends nothing and fails every
  response.

## Known hazards
- **Buffered and awaited handlers get whole bodies.** Their request body is gathered
  into one `conn_pool` buffer, and past it into the stream's arena (up to
  `limits.max_body`), before the handler runs, and their response into `resp_pool`
  buffers or a forwarded buffer before any of it goes; a handler that wants less held
  streams or pulls (above).
- **Parked DATA stalls the connection.** While a pulled body's DATA over its stream's
  buffers is parked (a peer over our window before it acknowledged our SETTINGS), the
  connection reads nothing more, so its other streams wait too, up to `read_timeout`. A
  slow reader within its window does not: its window holds its sender back.
- **No whole-request deadline unless one is configured.** `server_config::request_timeout`
  has no default: unset, a client that keeps a stream open and sends a frame before each
  `read_timeout` holds its request buffer (at most `max_request_buffers` per connection)
  as long as it likes. Set, the request is answered 408 at it (the web hosts set it to
  HTTP/1.1's `head_timeout` plus `body_timeout`).
- **A response held back by its stream's window has no deadline.** A client that never
  reopens a stream's window, and sends a frame before each `read_timeout`, holds that
  response's buffers: `write_timeout` bounds each write to the stream, and a streaming
  handler's piece waiting to be taken, but not a buffered response waiting for window.

## Not supported
- TLS itself: the server runs over any byte stream, and the composition chooses it on
  ALPN "h2" (`platforms/web-host`, `examples/https`).
- Upgrade from HTTP/1.1 (`Upgrade: h2c`): removed by RFC 9113 (3.1); not offered.
- Server push (the client sends SETTINGS_ENABLE_PUSH = 0; the server never pushes).
- Extended CONNECT (RFC 8441), and CONNECT tunnels: a CONNECT request reaches the handler
  as any request.
- Trailers in a buffered handler's response (`http::response` offers none on any version);
  a streaming response's `add_trailer` sends them, after its body.
- A dynamic table in the server's encoder by default (`connection_storage`'s
  `EncoderTable` enables one).

## Verification
- `http2_hpack_test`: RFC 7541 Appendix C.1 to C.6, each example decoded and encoded byte
  for byte (the integers and Huffman alone are `field_coding_test`'s); table eviction,
  compaction and the self-evicting name of 4.4; size update rules; an HPACK bomb counted,
  not stored; the hpack-test-case corpus (decision 0048: stories 00 to 03 of each encoder
  vendored in `tests/hpack-test-case`, MIT; the whole corpus when installed in
  `~/.local/opt/hpack-test-case`), each story decoded, re-encoded by ours and decoded again.
- `http2_connection_test`: 45 frame-error cases, each checked as a connection error
  (GOAWAY with its code) or a stream error (RST_STREAM, no GOAWAY); SETTINGS taking effect
  on acknowledgement; windows at 2^31-1 and one past, negative windows after a SETTINGS
  change; CONTINUATION in and out; the abuse limits; GOAWAY in both roles; 22 malformed
  requests and 8 response cases; RFC 9218 ordering; `config::valid` and a connection
  built with an invalid config. `http2_priority_test`,
  `http2_prepared_test` and the compile-fail `http2_prepared_refused_*`.
- `http2_heads_test`: a listed `http::prepared_head` goes as its HPACK image, an unlisted
  one field by field (an unlisted head beside a listed one keeps its own fields), and both
  decode to the fields the run-time head has, in order; without an encoder table the image
  is the run-time block byte for byte.
- `http2_adapter_test` (the simulated twin): server and client over simulated streams,
  with chunked delivery, partial writes and three seeds; concurrent streams, bodies past
  the windows, 413, 431, 500, 503, refused streams retried, graceful stop, idle timeout,
  an HTTP/1.1 request answered with GOAWAY(PROTOCOL_ERROR); the server and client configs'
  `valid()` and their refusals (the accept loop, a connection, `exchange`); the arenas
  (pages taken and given back, taken past the connection, a memory refusing everything,
  refusing at each allocation site of a request (503) and of a response, a handler that
  frees the arena it took: a HEAD answered without content, in a forked child; a throw
  giving `on_failure` an empty head; a pulling handler's trailers after an early take),
  with request and response trailers sent by a peer driven frame by frame; a connection
  whose task's frame is refused closed and counted, the next one served.
- `http2_awaited_test`: the awaited kind (handlers running at once, capped at the
  streams setting, past `read_timeout`, stopped by a reset, a close and the server's
  stop, a reset stream's slot refusing the next), both kinds' failure boundary, and
  a handler's `always_fields` on handler, error and limit answers.
- `http2_streaming_test`: pulled bodies, the client driven frame by frame: a body many
  times the connection buffer through the streaming and the pulling kinds, the mixed kind
  (a claimed request streamed beside a buffered or pulled one; its stop at a reset and at
  the peer's close), a slow reader's window held closed while other streams on the
  connection complete (their completion order pinned), 413 mid-body, a reset and a close
  mid-body, 408, DATA parked before our SETTINGS were acknowledged (stored once the reader
  takes room, or its stream reset; another stream's response written during the park
  flushed then), a response longer than a response buffer, a streamed response's trailers
  (six, after a 40,000-byte body finished at once or flushed in pieces, or after no body;
  dropped for HEAD; a section over `response_room` resetting the stream; a CR LF and a
  `content-length` refused), a throw before and after the head, `failure_response`
  answering a throw before the head (its HPACK set, a HEAD's length, after a failed body,
  the buffer of the unsent piece, none free: a bare 500; not after the head or an
  `abort()`), and a handler that took the arena into a local and freed it (a HEAD's writes
  dropped; a throw, after a take at once or at the body's end, giving `on_failure` an
  empty head); a streamed response with more added fields than `inline_fields`; the
  whole-request deadline (`request_timeout`): a body trickled in before each
  `read_timeout` answered 408 at it for the buffered, streaming and mixed kinds beside
  streams answered as usual, none when unset, a deadline left by an ended request not
  ending the connection, and a negative one refused.
- `http2_altsvc_test` (7 cases): the ALTSVC frame of a handler naming alternative
  services (RFC 7838 4): one per connection on stream 0 before the response's HEADERS,
  the origin lower case without port 443 (another port and an IPv6 literal kept), an
  authority it cannot name skipped for the next request's, the authority length at its
  limit and one past, an empty value or no `alt_svc()` sending none, the peer's frame size
  at its limit and one past, an output buffer one octet short.
- `http2_told_test` (1 case): a handler's `stream_started` before each call, and its
  `response_written` per stream only after the write that carried its END_STREAM, the
  small response told before the large one's last frame.
- `http2_pieces_test`: frames longer than a full input (`receive`'s `in_full`), each type
  taken in pieces with a whole frame's checks.
- `http2_pool_test`: connection buffers smaller than a frame; what an idle and a busy
  connection hold; a dry pool answered at once: a connection closed (its half pair given
  back), a request's missing output buffer closing its connection, its body refused with
  REFUSED_STREAM, each within 100 ms of virtual time, and the next one served once buffers
  are back. `http2_streaming_test` has the pulled body's 503.
- `http2_bodies_test` (8 cases): a 60 KiB body to a buffered and to an awaited handler
  (gathered past its buffer), a 100 KiB buffered response and its HEAD, twenty added
  fields in one HEADERS and more than the server's own field table holds, a gathered
  body's memory refused (503), and a body over `max_body` (413).
- `http2_interop`: h2spec 2.6.0 (pinned by SHA-256, decision 0048) against `http2_hello`
  on io_uring sockets, 146 tests, 146 passed; curl 8.5.0 with nghttp2 1.59.0
  (`--http2-prior-knowledge`: GET, a body, three requests on one connection, a 413). Each
  tool that is not installed is skipped, never passed. `http2_stream_interop` runs the
  same against `http2_stream_hello`, a streaming handler reading each body as its DATA
  arrives, so h2spec's flow-control cases meet windows reopened only as it reads.
- Fuzz targets `http2_connection_fuzz` (either role, with an adapter's actions between
  pieces) and `http2_hpack_fuzz` (blocks sharing a table, round trip through the encoder).
- Mutations (`tools/mutate.py --spec tests/mutations.json`, each killed): the awaited
  kind's wake, stop, drop and refusal, the failure boundary, `always_fields`; a request's
  fields and trailers reaching the handler, each arena check (a refusal of the memory at
  each site of a request, a full client arena at each site of a response, given back once
  the HEADERS are written), the configs' `valid()` and where each is refused, the
  rapid-reset budget, the CONTINUATION bound, the block storage bound, block contiguity,
  the connection and stream window overflow checks, the stream receive window, the
  SETTINGS flood bound, DATA padding at its boundary, the SETTINGS_MAX_FRAME_SIZE range,
  streams above our GOAWAY, a later GOAWAY's last stream, the RFC 9218 alternation,
  STREAM_CLOSED after a reset, whitespace in values we send, size updates over the
  setting, eviction, `max_request_buffers`, and 413.
- Compliance: `research/protocols/compliance/rfc9113.md`, `rfc7541.md`.

## Benchmarks
`benchmarks/http2_bench.cpp`: HPACK decoding of a browser request block, encoding of a
response block, Huffman both ways, and the connection receiving a request and writing a
1 KiB response. 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not
pinned), linux-clang (clang 20, optimized), under the measurement lock at a 1-minute load
of 0.98 to 1.06, `tools/bench/collect.py --runs 5 --ab BEFORE http2_bench`, fastest
median of five. BEFORE is `http2_bench` built at the commit before
`connection::consume` was split into its connection and stream halves (4ada2738's
parent); the split costs nothing measurable:

| Benchmark | before the split (ns/op) | now (ns/op) | now/before |
|---|---|---|---|
| HPACK decode a browser request block (table primed) | 2,717 | 2,710 | 0.997 |
| HPACK encode a response block (no dynamic table) | 509.4 | 508.8 | 0.999 |
| Huffman encode and decode a 72-octet user agent | 736.8 | 737.1 | 1.000 |
| connection receives a request and writes a 1 KiB response | 3,553 | 3,496 | 0.984 |
