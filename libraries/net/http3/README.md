# http3

Status: experimental (0.1.0). Decision 0125.

Names: target `vtr::http3`, include `<vtr/http3/...>`, namespace `vtr::http3`.

HTTP/3 (RFC 9114), the server side: the frames, stream types, settings and error codes,
and a sans-I/O server connection over a borrowed `quic::connection` that turns its
streams into `http`'s request heads and writes the responses it is given. It owns no
socket, executor, timer or TLS session: the caller drives QUIC and hands each event on.
Field sections go through `qpack`. It is not a client and does not push.
[USAGE.md](USAGE.md) shows it in use.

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
- An object for each request for a handler with a `for_one`, and for such a handler an end
  with two signals: `ending`, then `stop` for the answers that take too long.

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

Examples: `examples/http3_first.cpp` (a server on io_uring with TLS 1.3, asked by curl
over HTTP/3), `examples/http3_test.cpp` (its handler tested over simulated datagrams) and
`examples/http3_connection.cpp` (`server_connection` driven from a loop of one's own).

Standards: RFC 9114 (June 2022); RFC 9204 through `qpack`.

Untrusted input: every stream a peer opens (frames, SETTINGS, field sections, QPACK instructions); the frame reader fuzzed by `http3_frame_fuzz`, field sections by `qpack_fuzz`, and the whole server connection (every stream, trailers and the response kinds) over a QUIC connection by `http3_server_fuzz`.
Footprint gate: `http3_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc9114.md`, `rfc9204.md`.

## Files
- `include/vtr/http3/frame.hpp`: the type, setting and error-code constants,
  `settings`, `apply_setting`, the frame writers, `frame_piece` and `frame_reader`.
- `include/vtr/http3/connection.hpp`: `config`, `event`, `stats`, `server_connection`.
- `include/vtr/http3/server.hpp`: `server_config`, `server_stats`, `server` (the handler
  kinds over `quic::driver`; `serve` with a watch called after each connection's turn,
  before it when the watch has `may_go_on`, which can refuse a client, and after its
  packets went when it has `sent`; a handler with
  `stream_started(connection, stream)` is told each call's connection).
- `include/vtr/http3/detail/server_impl.hpp`: the server's sessions, request runs, the
  awaited and pulling kinds, and the drain.
- `include/vtr/http3/detail/server_answer.hpp`: the refusals, a buffered response, the
  response head, and a failed handler's answer.
- `include/vtr/http3/detail/server_one.hpp`: the objects for each request, `serve` with a
  time for the last answers, and the refusals in the handler's words.
- `include/vtr/http3/detail/address_shares.hpp`: how many live connections each address
  has (`max_connections_per_address`).
- `include/vtr/http3/detail/server_stream.hpp`: the pulled kinds' body reader and the
  streaming kind's response stream.
- `include/vtr/http3/testing/client.hpp`: `testing::exchange` and `testing::client`, a
  hosted HTTP/3 client for tests and twins.
- `include/vtr/http3/detail/bytes.hpp`: `byte_queue`, a growing octet queue on the heap.
- `include/vtr/http3/detail/fields.hpp`: field name and value checks (mirrored in
  `libraries/net/http2/include/vtr/http2/detail/fields.hpp`); Host against `:authority`
  is http's `detail::same_authority`, which http2 shares.
- `include/vtr/http3/detail/stream_record.hpp`: the per-stream record the sources share.
- `src/frame.cpp`: the frame codecs and reader.
- `src/connection.cpp`: start, stream records, events, the control and QPACK streams.
- `src/request.cpp`: request streams: frames, field sections, the request head, the body
  gathered or pulled (`read_body`, `gather`).
- `src/arriving.cpp`: the time that a request has to arrive.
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
the driver's and `serve`'s frames, one each, are the default pool's and are taken when
`serve` is called, none after that); each takes one response buffer from the responses
pool (none free: 503 at once, `no_response_buffer`). A streaming write waits while the
stream's queued output is over `write_window`, bounded by `write_timeout` (then the stream
is reset). Its `flush()`, and a write with `io::flush`, wait until the socket has taken
the packets with all that was written, bounded in the same way from the last octet that
went; when the socket refused a packet of the connection, until the client has
acknowledged it all. All is the head with what QPACK's encoder stream says for it, the
pieces, and behind `finish()` the response's end. Both are false when the stream was reset
meanwhile, whoever did it, and its octets with it. One task at a time writes or flushes a
response.

What handlers write with `io::more`, or without a level, shares datagrams. Full ones go at
once. Less than one waits while the tasks that are ready run once, and goes with what they
bring; that repeats while each round brings more, 16 times at most. An `io::write`, a
flush, a response's end or an acknowledgment takes it along at once. So on a server with
nothing else to do it goes at once, and behind a handler that computes for long it waits
for that, unless it was flushed. The last octets of a full stream buffer, less than a
datagram, wait for the client's next acknowledgment, when more of that response is to
come. Timers that can't run the ready tasks (`io::gives_rounds`) send everything at each
turn.

With `stall_timeout`
set, a response whose octets, queued here or held by QUIC and not acknowledged, make no
progress for that long is reset (H3_REQUEST_CANCELLED, `stall_timeouts`), each octet taken
or acknowledged restarting it; an answered request's record then stays until the client
has acknowledged its response. With `idle_timeout` set, a connection no request uses for
that long (none open, everything sent on request streams acknowledged, so a response still
in QUIC's stream buffer is a use) gets a GOAWAY (`idle_closes`) and, unless its client
closes it first, is closed one `idle_timeout` later (H3_NO_ERROR). Both deadlines come
from one timer of the server's. With `max_connections_per_address` set, a connection one
past it from an address whose handshakes have completed is closed at its own handshake's
end (H3_EXCESSIVE_LOAD, `address_refusals`). The pulled kinds (pulling, streaming, mixed)
start at the request's head; their body reader takes a 4096-octet piece buffer
(`body_reader::chunk_bytes`) from the request's arena at its first read, reads QUIC no
further than that buffer, and waits for input at most `read_timeout` (408); a body past
`max_body` is 413. The server's end fails a read that waits (`canceled`): a handler that
streams and has an object for each request (`for_one`) at the stop, any other one of these
at `serve`'s `stop`. What the handler says after that goes out: a byte, a trailer, another
status, or `finish()`. One that returns without a word is answered with 503, or reset when
its head has gone, whatever it wrote before: an echo that the end cut has written a part,
which no client may take for the whole. A mixed handler's request it does not stream is
gathered first. A peer's reset or the connection's end cancels the request's stop token.
`serve`'s stop sends each connection a GOAWAY (RFC 9114 5.2: a request opened later is
refused with H3_REQUEST_REJECTED, one taken goes on), refuses each client that comes after
it (CONNECTION_REFUSED, without a slot), closes a connection whose handshake
ends after it (H3_NO_ERROR), closes a connection once its client has acknowledged the
GOAWAY and every answer, each response to its end (H3_NO_ERROR, `acknowledged_closes`;
quic's `send_acknowledged`, so a lost packet's octets wait) a closing period (three PTOs,
RFC 9000 10.2) after that acknowledgment, so a client whose application reads behind its
QUIC stack gets every octet, never past `drain_timeout`, leaves the others to their client
to close for at most `drain_timeout` and closes the rest then (H3_NO_ERROR,
`drain_closes`), or at once when `server_config::cut` is requested, the same as HTTP/1.1's
and HTTP/2's. `serve` returns once every connection is closed and its CONNECTION_CLOSE has
gone to the socket, at the latest `server_config::last_words` (100 ms) after
`drain_timeout` or the cut, the handlers still running stopped, and every request's task
has ended. It waits for no closing period, so close the socket then or serve again: RFC
9000 10.2 lets a program end these states early when it closes its UDP socket, and says
that one which keeps it for new connections SHOULD NOT. A client whose one
CONNECTION_CLOSE was lost learns of the end from its own idle timeout.

Cancellation: a peer's RESET_STREAM drops the request's record; a peer's STOP_SENDING
drops its response, and the request is not offered. Whenever a request stream's input is
no longer read before its end or its sections' decoding (a reset read, a stream error, an
answer of the server's own, a STOP_SENDING either way, a record released, swept or
retired), a section waiting on the encoder stream is dropped and one Stream Cancellation
goes on the decoder stream (RFC 9204 2.2.2.2), so the peer's encoder unpins its entries.
`abandon` resets a request with H3_REQUEST_CANCELLED. Who ends a request without reading
its body to the end (an answer, `abort()`, a throw, a client that cancels) owes nothing:
the client is told to send no more (STOP_SENDING), what has come is dropped, and it can
open another stream for this one.

### Errors

Nothing throws; every function is `noexcept`. Every failure is a peer's input or an
exhaustion (decision 0096 item 4.3, decision 0124), and a value: a connection error closes
the QUIC connection with its code (`close_code`, and an `event_kind::closed`); a stream
error resets the stream with RESET_STREAM and STOP_SENDING. A refused heap is: the tables,
a connection error (H3_INTERNAL_ERROR); a stream's record, the request rejected
(H3_REQUEST_REJECTED); input kept behind a blocked section or a head offered early, the
request rejected the same way; a section, scratch or arena, a 503; a response's buffers,
`respond` false and the stream reset with H3_INTERNAL_ERROR, the connection and QPACK's
state untouched (`respond_data` false alone: the caller releases, and `server` then resets
the stream with H3_REQUEST_CANCELLED). `respond` is false, too, for a stream with no
request offered. `server` answers a head that found no memory, or is larger than the
client takes, with 503, and one of more than 64 fields with 500; the stream is reset when
that finds no memory either. A streaming handler's `write()` and `flush()` are false then,
and the client has its answer when the handler has returned: until then the request is the
handler's.

`server` is `http`'s handler boundary (decision 0096 item 19): a handler's exception is
caught, reported to its `on_failure`, and answered by its `failure_response` (else a 500)
when no head has gone out, else the stream is reset with H3_INTERNAL_ERROR; it is counted
in `handler_failures`. The constructor of a handler's `for_one` may throw too: that
request is answered 500, counted there. Nothing else in the server throws.

## Limits and frames

No compile-time limit (decision 0124); `config` holds the run-time ones: the field section
size we advertise (a larger decoded section is 431; one longer than four times it is not
gathered), our QPACK table and blocked streams, our encoder's table and section records,
`decoder_backlog` (the decoder stream's instructions held while QUIC has no credit for
them: past it, H3_EXCESSIVE_LOAD), and `max_body` (past it, 413). While the encoder stream
holds instructions QUIC has no credit for, the encoder inserts nothing; a response section
past the peer's SETTINGS_MAX_FIELD_SECTION_SIZE is not sent (the call fails as a refused
heap's does, counted in `oversized_sections`). A frame header is at most
`max_frame_header_size` octets; a control-stream frame other than SETTINGS is at most an
integer's 8 octets. Reads go through a 512-octet stack buffer. `server_connection` has no
coroutines; `server` has one frame per running awaited or streaming request (the handler's
own frames beside it) and a session record per QUIC connection, both on the heap.

`server_config`'s defaults: `write_timeout` 10 s, `write_window` 32 KiB, `read_timeout` 30
s, `drain_timeout` 5 s; `stall_timeout`, `idle_timeout` and `max_connections_per_address`
none (the web hosts set `stall_timeout` to HTTP/1.1's `write_timeout`; HTTP/2's
`idle_timeout` is 30 s by default, HTTP/3's is off until set). Measured on the usage
guide's first program (`examples/http3_first.cpp`, with `tools/frames/frames.py list` and
`sizeof`): a streaming request's task frame is 800 bytes with GCC 14 and each
`response_stream::write` a frame of 272 bytes from the default frame pool; with Clang 20
the task's frame is 1744 bytes, the handler's and its writes' frames elided into it. One
connection slot of that program (a `connection_storage<16, 8192, 4096, 64>`, its
`quic::connection` and the TLS session) is 369,552 bytes with GCC 14.

## Known hazards

- **Many addresses that each keep taking can hold every slot.** `stall_timeout` resets a
  response that makes no progress for that long, `idle_timeout` ends a connection no
  request uses, and `max_connections_per_address` bounds one address's connections, each
  once configured (all are off by default); but a client that takes a little before each
  stall deadline is served for as long as it likes, and clients from as many addresses as
  there are slots, each doing so, hold them all. There is no minimum rate: nginx has
  none, and a bound between writes (nginx's `send_timeout`) never cuts a long download.
- **Without `request_times` a request may take as long as its client likes.** A client
  that begins one, never ends it and sends PINGs keeps its connection's slot:
  `idle_timeout` counts it as a connection in use, and `read_timeout` holds only for a
  body that its handler reads. A handler that has the function sets a time for the head
  and one for a body that is gathered; the late request is answered 408. Its clients get
  PINGs while they have a request open, so that `quic::config::idle_timeout` ends one that
  has vanished and none that waits.

Every other input the tests and the fuzz target reach is refused with its code or
answered, and nothing waits on memory.

## Not supported

- A client side, and server push (no MAX_PUSH_ID is acted on; push streams are refused).
- Trailers on a buffered or awaited response (`http::response` has no `add_trailer` in
  any version); a streaming response carries them.
- Extended CONNECT, WebTransport, datagrams, priorities (RFC 9218) and ORIGIN frames.
- Prepared QPACK sections (decision 0028): prepared heads are re-encoded per response.
- Sending reserved ("grease") settings, frame types and stream types (RFC 9114 7.2.4.1,
  7.2.8, 6.2.3: MAYs); the peer's are read and skipped.
- Counting a peer's repeated GOAWAY, MAX_PUSH_ID or unknown frames as abuse (RFC 9114
  10.5, a MAY): unknown frames are counted (`skipped_frames`) and skipped; what bounds the
  cost is QUIC's flow control.
- A handler's words (`refusal_response`) for what is refused before a request is offered:
  431, a 413 of a body that is given whole, and a 503 without memory for either have the
  status alone. HTTP/1.1 and HTTP/2 give theirs.
- Interim responses from the caller: the server sends the 100 (Continue) a 100-continue
  expectation asks for (RFC 9110 10.1.1) itself; `respond` and `respond_head` take a final
  status (200 to 599) and panic on any other, a 1xx included, and `http`'s handlers have
  no 103 (Early Hints).

## Verification

What each test checks is in `tests/README.md`.

- `http3_frame_test` (4 cases): the frame reader at every cut, SETTINGS.
- `http3_connection_test` (34 cases), `http3_streams_test` (28 cases), `http3_steps_test`
  (13 cases), `http3_pulled_test` (12 cases) and `http3_blocked_test` (7 cases), over
  quic's in-memory harness: streams, sections blocked on QPACK and their cancellation,
  frames, every 4.2 and 4.3.1 refusal and its accepted edge, what other implementations'
  suites send (frames cut at every octet, empty and over-long ones, streams reset or ended
  before their type and their credit given back, QPACK streams given no credit, the
  peer's section limit, 100-continue), QPACK both ways, responses whole and in
  steps, pulled bodies, the heap refusing each take, a lossy link.
- `http3_server_test` (33 cases, over the simulator's datagrams): each handler kind, a
  HEAD and a 304 whose handler wrote a body answered with their heads alone, the
  503s, 408, 413 and 431, a streaming status outside 200 to 599 answered 500,
  back-pressure and its timeout, resets, stop, a lossy link.
- `http3_server_alone_test` (6 cases, the same bench): each kind of answer, end and read
  of a handler seen by its client at once with nothing else happening at the server.
- `http3_arriving_test` (6 cases, over quic's in-memory harness): the time of a head and
  of a body, what has none, several at once, and a head that waits on QPACK.
- `http3_server_bounds_test` (16 cases, the same bench as `http3_server_test`): a handler
  with `request_times`, whose late request is answered and whose quiet client is asked; a
  request giving turns to its own
  connection alone, a head the heap refuses, a 503 the heap refuses releasing
  its request, the stall deadline (reset at it, also for a response held in QUIC's
  buffer; never for a client that keeps taking), the idle deadline (a GOAWAY, then a
  close, for a connection kept alive by PINGs; never for a request still arriving or a
  slow download), the connections per address (refused past it, a handshake never done
  not counted).
- `http3_for_one_test` (10 cases, the same bench): an object for each request, each block
  of memory refused in turn, the end's two signals, refusals in the handler's words.
- `http3_refused_frame_test` (2 cases, the same bench): the server's turns ask for no
  memory for a coroutine, and none that is refused costs a connection.
- `http3_server_sessions_test` (7 cases, the same bench): a deadline giving turns to its
  own connection alone, each connection's own deadline, a connection's state gone when it
  is made anew or the server ends, and each address's count against a plain table, also
  without memory.
- `http3_memory_test` (5 cases): QUIC's memory on demand, when its pool is dry: which
  answers are reset, and that the others go on.
- `http3_server_many_test` (3 cases): the instructions of a request with 1,000 connections
  against those with 10, a slot taken by another client while the first one's handler
  runs, and the server's end with 1,000 requests under way.
- `http3_server_stop_test` (20 cases, the same bench): the stop's GOAWAY, a request taken
  let end and a later one refused, a connection kept open after its last answer closed a
  closing period after its client has acknowledged it all (also over a lossy link, and
  with a client that reads behind its QUIC stack, which gets every octet), one still open
  closed at `drain_timeout` (also beside a stall deadline, and at once with zero), a
  handshake that ends later closed, a later client refused, serve returning with the last
  close, or at once with no connection open, and serving again; without a stop, a stray
  datagram or a refused client does not end a server that has no client. Over a socket
  with several sends on their way, one more: the stop ends with the last of them, though
  its client has gone.
- `http3_server_cut_test` (6 cases, the same bench): an upload that the server's end or
  the time cuts, and what its handler then says or does not say.
- `http3_flushed_test` (22 cases, the same bench): what the socket has when a flush says
  true, and what holds one up or ends it, a full network card included, also at the stop.
- `http3_flush_lost_test` (3 cases, the same bench): no flush says true when the stream
  was reset under it, and one behind `finish()` waits for the end.
- `http3_refused_head_test` (5 cases, the same bench): a head that can't go while the
  handler still has its request, in each way, with the client's reset and the handler's.
- `http3_unread_body_test` (3 cases, the same bench): who never reads a body gives its
  stream back, in each way, also over a line that loses packets.
- `http3_cut_test` (9 cases, the same bench): `server_config::cut` before, at and after
  the stop, and that nobody holds the server's end: a client that comes, one that answers
  late, a socket that takes nothing or never ends a send.
- `http3_rounds_test` (11 cases, the same bench): how many datagrams the small writes of
  several streams take, and that what waits goes.
- Eight of these suites run again over a socket whose sends cost less together, where
  QUIC's driver has several on their way (`http3_cut_together_test` and the like).
- `http3_late_status_test` (3 cases, the same bench): a status that changes after the
  first write, a write of nothing that sends the head, and each piece of memory that a
  streamed answer asks for refused in turn.
- `http3_frame_fuzz`, `http3_server_fuzz`: the frame reader, and a client's streams into
  the server connection.
- The usage guide's examples (`http3_first_runs` asked by curl over HTTP/3,
  `http3_test_runs`, `http3_connection_runs`); `vtr_freestanding_probe` on every
  freestanding preset.
- Mutations: `tests/mutations.json`, eleven entries surviving by design
  (`tests/README.md`).

## Benchmarks

First numbers, from `http3_bench` (`tools/bench/collect.py --runs 5`, the fastest median of
5 runs): Intel Core i7-4810MQ at 2.80 GHz, 8 hardware threads, Clang 20.1.2, optimized,
not pinned, under the machine lock with the 1-minute load average 0.10 to 0.24.

| Benchmark | ns/op |
|---|---|
| read 64 DATA frames of 1 KiB in 1200-octet pieces | 1437.9 |
| a GET answered and read back over the in-memory QUIC link | 43590.9 |

The GET includes QUIC's costs over the harness's in-memory link.

Many connections: `hello_web`, a Linux process on one core, asked by the load tool with four
threads over loopback (`build/linux-clang/vtr/load/load https://127.0.0.1:8443/ --http3
--connections N --rate 2000 --threads 4`; without `--rate` in the closed loop). AMD Ryzen 9
5950X, 32 hardware threads, Clang 20.1.2, load average under 1 before each run, the median of
three.

| Connections | Asked | Answered a second | P50 | P99 | Lost with their connection | Peak memory |
|---|---|---|---|---|---|---|
| 100 | 2,000/s | 1,989 | 103 us | 165 us | none | 17.9 MB |
| 10,000 | 2,000/s | 1,989 | 110 us | 175 us | none | 606.6 MB |
| 40,000 | 2,000/s | 2,000 | 125 us | 3.29 ms | none | 2,421.1 MB |
| 10,000 | closed loop | 31,347 | 47.7 ms | 57.9 ms | 7.4 % | 709.6 MB |
| 40,000 | closed loop | 21,007 | 287 ms | over 25 s | 0.18 %, and 4.7 % unanswered | 2,703.9 MB |

So 10,000 connections are served as 100 are, and of 40,000 no request is lost at that
rate. The row of 40,000 at 2,000/s was taken in runs of 30 s on a computer that others
used (load average about 10; the P99 was 489 us, 3.29 ms and 3.93 ms), with the server's
core at 23 %. The closed-loop rows are older than the driver's backlog
(`quic/detail/backlog.hpp`): there the one UDP socket dropped datagrams.
