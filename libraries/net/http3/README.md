# http3

Status: experimental (0.1.0). Decision 0125.

Names: target `vtr::http3`, include `<vtr/http3/...>`, namespace `vtr::http3`.

HTTP/3 (RFC 9114), the server side: the frames, stream types, settings and error codes,
and a sans-I/O server connection over a borrowed `quic::connection` that turns its
streams into `http`'s request heads and writes the responses it is given. It owns no
socket, executor, timer or TLS session: the caller drives QUIC and hands each event on.
Field sections go through `qpack`. It is not a client and does not push.

- Frames: DATA, HEADERS, SETTINGS, GOAWAY, MAX_PUSH_ID and CANCEL_PUSH read at any
  seam, unknown types skipped, HTTP/2's reserved types refused.
- The control stream and the SETTINGS exchange; the QPACK encoder and decoder streams,
  blocked sections included; the peer's streams by type, each critical one at most once.
- Request streams: HEADERS, DATA and trailers in order, decoded and checked (RFC 9114
  4.2, 4.3.1) into `http::request_head`, the body gathered in the stream's arena, or,
  offered at the head (`config::offer_heads`), read as it arrives with QUIC's credit
  following the reads; the trailers checked as the head's fields (a pseudo-header field
  in them refused, 4.3) and given as the head's `trailers()`.
- Responses encoded through QPACK as HEADERS and one DATA frame, or in steps (a head,
  then DATA pieces, then optionally trailers as a last HEADERS frame) with the queued
  output reported for back-pressure; a streaming handler's `add_trailer` sends them.
- Every connection and stream error with its H3 or QPACK code; 413, 431 and 503 answered
  without the caller; GOAWAY.
- A server over `quic::driver` that runs `http`'s handler kinds (buffered, awaited,
  pulling, streaming, mixed) per request, the same handler object HTTP/1.1 and HTTP/2
  serve (decision 0125 item 8), with the head's prepared and always-sent fields.

API: `vtr/http3/connection.hpp` (`server_connection`, `config`, `event`, `body_piece`,
`stats`),
`vtr/http3/server.hpp` (`server`, `server_config`, `server_stats`), `vtr/http3/frame.hpp`
(`frame_reader`, `frame_piece`, `settings`, `error_code`, the type constants,
`write_settings`, `write_frame_header`, `write_integer_frame`), and for tests and twins
`vtr/http3/testing/client.hpp` (a hosted HTTP/3 client run as a QUIC application).

```cpp
http3::server_connection h3(quic_connection, memory);   // memory: alloc::arena_memory
quic::event e;
while (quic_connection.poll_event(e)) h3.on_quic_event(e);
http3::event ev;
while (h3.poll(ev))
  if (ev.kind == http3::event_kind::request)
    h3.respond(ev.stream, 200, fields, body);            // request_head(ev.stream) first
```

Example: `examples/hello.cpp` (a GET answered over quic's in-memory link).

Standards: RFC 9114 (June 2022); RFC 9204 through `qpack`.

Untrusted input: every stream a peer opens (frames, SETTINGS, field sections, QPACK instructions); the frame reader fuzzed by `http3_frame_fuzz`, field sections by `qpack_fuzz`, and the whole server connection (every stream, trailers and the response kinds) over a QUIC connection by `http3_server_fuzz`.
Footprint gate: `http3_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc9114.md`, `rfc9204.md`.

## Files
- `include/vtr/http3/frame.hpp`: the type, setting and error-code constants,
  `settings`, `apply_setting`, the frame writers, `frame_piece` and `frame_reader`.
- `include/vtr/http3/connection.hpp`: `config`, `event`, `stats`, `server_connection`.
- `include/vtr/http3/server.hpp`: `server_config`, `server_stats`, `server` (the handler
  kinds over `quic::driver`; `serve` with a watch called after each connection's turn).
- `include/vtr/http3/detail/server_impl.hpp`: the server's sessions, request runs, the
  awaited and pulling kinds, and the response head.
- `include/vtr/http3/detail/server_stream.hpp`: the pulled kinds' body reader and the
  streaming kind's response stream.
- `include/vtr/http3/testing/client.hpp`: `testing::exchange` and `testing::client`, a
  hosted HTTP/3 client for tests and twins.
- `include/vtr/http3/detail/bytes.hpp`: `byte_queue`, a growing octet queue on the heap.
- `include/vtr/http3/detail/fields.hpp`: field name and value checks (mirrored in
  `libraries/net/http2/include/vtr/http2/detail/fields.hpp`).
- `include/vtr/http3/detail/stream_record.hpp`: the per-stream record the sources share.
- `src/frame.cpp`: the frame codecs and reader.
- `src/connection.cpp`: start, stream records, events, the control and QPACK streams.
- `src/request.cpp`: request streams: frames, field sections, the request head, the body
  gathered or pulled (`read_body`, `gather`).
- `src/response.cpp`: responses, answers made here, stream errors, output queues.

## Ownership, cancellation, allocation

The caller owns the `quic::connection` and the `alloc::arena_memory`, which must outlive
the server connection, and keeps driving QUIC (its timers and datagrams). The QPACK
tables, the decoder's scratch and the encoder's records are one heap block, taken when
the handshake completes; each stream has a record on the heap; queued output, gathered
sections and partial instructions grow on the heap (from 256 octets, doubling); a
request's head and body live in its stream's arena. All of it goes back when its stream
ends or the object is destroyed. Nothing suspends. `request_head` and `request_body` are
valid until `respond`, `release` or `abandon` for that stream: a request `poll` offered
is claimed, and its record stays (a reset reported as `event_kind::reset`) until the
caller releases it. `respond`, `respond_head` and `respond_data` copy their arguments.

`server` borrows its socket, timers, pools, handler, arena memory, config and counters,
all of which must outlive `serve`. Each awaited or streaming request is a coroutine whose
frame comes from the server's `Frames` (the default pool unless the fourth template
argument names another `frame_allocator_source`; a refused frame: 503 at once, `no_frame`;
the driver's and `serve`'s frames are the default pool's); each takes one response buffer
from the responses pool (none free: 503 at once, `no_response_buffer`). A streaming write
waits while the stream's queued output is over `write_window`, bounded by `write_timeout`
(then the stream is reset). The pulled kinds (pulling, streaming, mixed) start at the
request's head; their body reader takes a 4096-octet piece buffer
(`body_reader::chunk_bytes`) from the request's arena at its first read, reads QUIC no
further than that buffer, and waits for input at most `read_timeout` (408); a body past
`max_body` is 413. A mixed handler's request it does not stream is gathered first. A
peer's reset or the connection's end cancels the request's stop token; `serve` returns
after the driver's loop and every request's task has ended.

Cancellation: a peer's RESET_STREAM drops the request's record (and a section it left
unread is cancelled on the decoder stream, RFC 9204 4.4.2); a peer's STOP_SENDING drops
its response. `abandon` resets a request with H3_REQUEST_CANCELLED.

### Errors

Nothing throws; every function is `noexcept`. Every failure is a peer's input or an
exhaustion (decision 0096 item 4.3, decision 0124), and a value: a connection error
closes the QUIC connection with its code (`close_code`, and an `event_kind::closed`); a
stream error resets the stream with RESET_STREAM and STOP_SENDING. A refused heap is: the
tables, a connection error (H3_INTERNAL_ERROR); a stream's record, the request rejected
(H3_REQUEST_REJECTED); a section, scratch or arena, a 503; a response's buffers, `respond`
false and the stream reset with H3_INTERNAL_ERROR, the connection and QPACK's state
untouched. `respond` is false, too, for a stream with no request offered.

`server` is `http`'s handler boundary (decision 0096 item 19): a handler's exception is
caught, reported to its `on_failure`, and answered by its `failure_response` (else a
500) when no head has gone out, else the stream is reset with H3_INTERNAL_ERROR; it is
counted in `handler_failures`. Nothing else in the server throws.

## Limits and frames

No compile-time limit (decision 0124); `config` holds the run-time ones: the field
section size we advertise (a larger decoded section is 431; one longer than four times
it is not gathered), our QPACK table and blocked streams, our encoder's table and
section records, and `max_body` (past it, 413). A frame header is at most
`max_frame_header_size` octets; a control-stream frame other than SETTINGS is at most an
integer's 8 octets. Reads go through a 512-octet stack buffer. `server_connection` has no
coroutines; `server` has one frame per running awaited or streaming request (the
handler's own frames beside it) and a session record per QUIC connection, both on the
heap.

## Known hazards

None known: every input the tests and the fuzz target reach is refused with its code or
answered, the heap's refusal at each take is a bounded outcome, and nothing waits on
memory.

## Not supported

- A client side, and server push (no MAX_PUSH_ID is acted on; push streams are refused).
- Trailers on a buffered or awaited response (`http::response` has no `add_trailer` in
  any version); a streaming response carries them.
- Extended CONNECT, WebTransport, datagrams, priorities (RFC 9218) and ORIGIN frames.
- Prepared QPACK sections (decision 0028): prepared heads are re-encoded per response.

## Verification

- `http3_frame_test` (4 cases): frames found at every cut of the input, a cut header
  held, SETTINGS written and applied once each with HTTP/2's reserved identifiers
  refused, one-integer payloads.
- `http3_connection_test` (32 cases, over quic's in-memory harness with a scripted
  client): the streams and SETTINGS; GET, HEAD, 204 and POST bodies; Cookie crumbs; every
  4.2 and 4.3.1 refusal, an http(s) request without an authority among them, and Host
  standing for :authority; request trailers kept, refused (4.2, 4.3), past the limit and
  with the heap refusing each take; frame order on request and control streams; stream
  types; critical streams closed; QPACK both ways with a blocked section, its limit, bad
  instructions, Insert Count Increment and Stream Cancellation; 413, 431, GOAWAY and
  abandon; the heap refusing each take in turn; ten requests over a lossy, reordering link
  at three seeds; `config::valid` and the constructor's panic.
- `http3_steps_test` (12 cases): a response in steps, lowercased, its declared length and
  a caller's never, HEAD, steps out of order, the heap refused, back-pressure, claimed
  requests and release; trailers after the DATA, none, after a response without content,
  and refused by the heap.
- `http3_pulled_test` (11 cases, the same harness): a request offered at its head, its
  body read in pieces with credit following the reads, a read past frame octets, the
  framing the head says, trailers (blocked on the encoder stream, past the limit), a
  Content-Length broken, the rest refused after an early answer, a reset, `gather`.
- `http3_server_test` (29 cases, over the simulator's datagrams with QUIC's test
  handshake): each handler kind, fields, a serve's watch called after each turn, request
  trailers to a buffered and a streaming handler, a streaming response's trailers (past
  the inline ones; dropped without content), a streaming handler given the QUIC
  connection's peer (`http::peer_streaming_handler`), a throw before and after the head,
  503 on no response buffer (buffered and awaited) and on a refused task frame, a 431
  counted in `protocol_answers`, a pulled body past the stream's credit, a stalled reader
  holding the client back, 413 and 408 on a pulled body, an early answer's STOP_SENDING, a
  mixed handler's gathered and pulled bodies and a gathered 413, back-pressure and its
  timeout, a peer's reset, stop, a lossy link at three seeds.
- `http3_frame_fuzz`: the frame reader, chunked reading equal to whole reading.
- `http3_server_fuzz`, 6 seeds: a client's streams into the server connection over
  quic's harness, answered whole, in steps with trailers, reset or held.
- `http3_hello_runs`: the example.
- `vtr_freestanding_probe` (`tests/freestanding/http3_probe.cpp`): the server template
  with a pulling and a streaming handler, built on every freestanding preset
  (qemu-cortex-m and qemu-riscv32 among them).
- Mutations: `tests/mutations.json`. Two entries survive by design: the 431 test of a
  decoded list size the decoder already reports as overflow, and `protocol_answers`'
  count at a connection's end, which no case reaches after the last turn's count.

## Benchmarks

First numbers, from `http3_bench` (`tools/bench/collect.py --runs 5`, the fastest median of
5 runs): Intel Core i7-4810MQ at 2.80 GHz, 8 hardware threads, Clang 20.1.2, optimized,
not pinned, under the machine lock with the 1-minute load average 0.10 to 0.24.

| Benchmark | ns/op |
|---|---|
| read 64 DATA frames of 1 KiB in 1200-octet pieces | 1437.9 |
| a GET answered and read back over the in-memory QUIC link | 43590.9 |

The GET includes QUIC's costs over the harness's in-memory link.
