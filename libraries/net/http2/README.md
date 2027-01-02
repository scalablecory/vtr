# http2

Status: experimental (0.1.0). Decision 0048.

Names: target `vtr::http2`, include `<vtr/http2/...>`, namespace `vtr::http2`.

HTTP/2 (RFC 9113) with HPACK (RFC 7541) and extensible priorities (RFC 9218), server and
client, cleartext with prior knowledge (RFC 9113 3.3, "h2c"). Over TLS, the composition
chooses it by ALPN and hands it the TLS stream (`platforms/web-host`). Like `http`, it
depends only on `http` (for its field type, handler types and prepared-set rules),
`field-coding` (HPACK's integers, string literals and Huffman code, which QPACK shares:
decision 0125), `core`, `coro`, `time`, `buffer`, `pools`, `charconv` and the `async-io`
concepts: no executor, TCP, `uring`, TLS or platform code. An application that serves only
HTTP/1.1 links none of it, and one that serves only HTTP/2 links no HTTP/1.1 parser (the
footprint gates below). [USAGE.md](USAGE.md) shows it in use.

- `vtr/http2/hpack.hpp` (`src/hpack.cpp`): the static table, a dynamic table (a FIFO byte
  region compacted in place, entries addressed through a ring of slots) in caller storage
  or growing from a page supply's heap, the decoder and the encoder. The decoder does
  bounded work per octet; a list over its limit is decoded (the table must stay in step)
  but not stored, and reported. The encoder lowercases names, announces table size changes
  (the smallest since the last block, then the final, 6.3) and uses a dynamic table only
  when given one.
- `vtr/http2/frame.hpp`: frame types, flags, error codes, settings, and writers for the
  control frames.
- `vtr/http2/priority.hpp`: `parse_priority` reads urgency and incremental from a
  Structured Fields Dictionary (RFC 8941), for the Priority field and PRIORITY_UPDATE.
- `vtr/http2/connection.hpp` (`src/connection.cpp`: construction, stream table, errors;
  `src/connection_receive.cpp`: framing and frames; `src/connection_pieces.cpp`: frames
  longer than the input; `src/connection_headers.cpp`: field blocks and their checks;
  `src/connection_send.cpp`: output): the sans-I/O connection for either role, with as
  many streams as the peer opens unless a limit is configured, each in a record of its
  own. `receive()` consumes whole frames, or a frame longer than a full input in pieces
  (`in_full`), and returns at most one event (headers, data, reset, stream error, GOAWAY,
  connection error); `write_control()` writes what the protocol owes (SETTINGS and their
  acknowledgements, PING answers, WINDOW_UPDATE, RST_STREAM, GOAWAY); `write_headers`,
  `write_request` and `write_data` write a stream's frames, `next_stream()` picks the
  stream to send on by RFC 9218 (lowest urgency first; within one, non-incremental streams
  by ID and incremental ones round robin, the two kinds alternating). Every request and
  response is validated (RFC 9113 8.1.1, 8.2, 8.3: pseudo fields, lowercase tokens,
  connection-specific fields, TE, Content-Length against DATA, Host against :authority)
  and Cookie crumbs are joined (8.2.3). RFC 7540 priority signals are parsed and ignored
  (5.3.2); SETTINGS_NO_RFC7540_PRIORITIES is sent as 1.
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
  handler runs as a child task per stream, at most `config::max_concurrent_streams` at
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
  handed to the stream below, which may hold it until the connection's next write (and
  with `stream_started(std::uint32_t)`, each call's stream before it), so an event log can
  end a request when its answer is queued; a handler without them compiles to the same
  code. A handler with a member type `for_one` (`http2::handler_for_each`) has one of them
  made from it for each request, in the stream's record: it serves that request alone, so
  it can keep what belongs to it, and goes with the record. The handler's response is an
  `http2::response`, which also takes an HPACK prepared set. Each request's head (method,
  path, authority, fields) and trailers are copied into its stream's `alloc::arena` over
  the composition's `alloc::arena_memory` (as `http`'s server: one of the connection's
  own, pages from the heap, when none is given), which the handler allocates from and may
  take. Requests are answered 413 (body over `limits.max_body`), 431 (fields over
  `max_header_list_size`) or 500 (an invalid status, or response fields over 4096 octets)
  without ending the connection.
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
  role, with its `config`, `stats` and events.
- `include/vtr/http2/client.hpp`: `client`, which multiplexes a batch of requests over an
  `io::byte_stream` and an `io::timer_service`.
- `include/vtr/http2/server.hpp`: `serve`, `serve_connection` and `server_connection`,
  the server over a byte stream with http's buffered, awaited and streaming handler kinds.
- `include/vtr/http2/server_stats.hpp`: `server_stats`, what the server counts.
- `include/vtr/http2/rounds.hpp`: `gives_rounds`, whether a timer service lets the
  handlers that are ready run once more before the connection writes (`io::gives_rounds`).
- `include/vtr/http2/detail/server_impl.hpp`: the server's connection loop: its
  streams' records, the reads, the writes, the stop and the closing GOAWAY.
- `include/vtr/http2/detail/server_dispatch.hpp`: the stream events: a request's head
  and body stored (a body past its buffer gathered into the stream's arena), its
  deadlines, and the handler called.
- `include/vtr/http2/detail/server_serve.hpp`: `serve` and `serve_connection`: a
  connection's task, and `serve`'s admission into the accept loop.
- `include/vtr/http2/detail/server_answer.hpp`: the answer: the response head (its
  fields, a list past the stack's table in the response's own memory), the body queued
  and written as DATA with the buffers past the response buffer, and the stream's end.
- `include/vtr/http2/detail/server_tasks.hpp`: the handler kinds that run as tasks: their
  end, the loop's wake, and the answer for an ended one.
- `include/vtr/http2/detail/server_stream.hpp`: pulled bodies: `body_reader`,
  `response_stream`, and DATA stored for the reader, parked when it does not fit.
- `include/vtr/http2/detail/server_posts.hpp`: how the loop takes a streamed response from
  its writer: the head, the pieces, the end.
- `include/vtr/http2/detail/server_rooms.hpp`: the rooms of a handler that takes them
  (`vtr/http/room.hpp`): `send_room`, the write of a slice, and the loop's side of both.
- `include/vtr/http2/detail/stream_tree.hpp`: the open streams of a connection, found by
  their ID: the connection's records, the server's and those of streams that were reset.
- `include/vtr/http2/detail/supply.hpp`: a block of memory for a record or a field block,
  and its return.
- `include/vtr/http2/detail/told_later.hpp`: the streams of which the handler is still to
  be told that their last frame went.
- `include/vtr/http2/detail/fields.hpp`: the field checks applied to field sections
  received and sent (Host against `:authority` is http's `detail::same_authority`, which
  http3 shares).
- `src/connection.cpp`: construction, the stream table and errors.
- `src/connection_receive.cpp`: input: the preface, framing and every frame type but the
  field blocks.
- `src/connection_pieces.cpp`: a frame longer than a full input, taken in pieces
  (`receive`'s `in_full`).
- `src/connection_headers.cpp`: HEADERS and CONTINUATION, decoding and the request,
  response and trailer checks.
- `src/connection_send.cpp`: output: owed control frames, field blocks, DATA within the
  windows, resets and GOAWAY.
- `src/connection_lines.cpp`: which stream sends next: the lines of streams that can send.
- `src/hpack.cpp`: HPACK decoding, the dynamic table and the encoder.

## Ownership, cancellation, allocation
The connection core takes memory when something needs it, from the `memory` it is given or
else from `alloc::default_pool`, which all connections of a core share. Each open stream
has a record, from its HEADERS to its end, and each that we reset a smaller one until the
peer must have read of it (the ACK of a PING of ours). A field block that comes in several
frames has room from its first to its last, and a decoded list from its block's end until
`release_fields()`: the server calls that before it waits for anything, which an assertion
at that place checks, so all connections of a core decode in the same block. The HPACK
decoder's table doubles as the peer fills it, up to `header_table_size` (at least the 4096
octets the peer may use before our SETTINGS), and goes with the connection. The server has
a second record for each stream, which lasts as long as its handler. A connection without
a stream holds its object, the table and its input buffer. DATA payloads and decoded
fields in an event are borrowed from the input and that room until the next `receive()`.
The server copies each request's head out of the event into its stream's arena when its
HEADERS arrive (with a body or without), and the trailers when they arrive, taking pages
from the arena memory as they need them; the pages go back once the response's HEADERS are
written, unless the handler took them (`http::request::take_arena(into)`). The server
reads whether a request is HEAD when its HEADERS arrive and nothing of the head after a
take, which may be into a local the handler lets go: a handler that throws after one gives
`on_failure` and `failure_response` an empty head, and a pulling handler that takes before
its body's end gets no trailers (they would go into the head it freed). No arena has a
ceiling: `max_header_list_size` bounds a head (a list is counted with 32 octets per field,
an entry's size). The client copies each response's fields and trailers into the caller's
arena (`client_response::arena`, an `alloc::arena*`); none for a response with fields
fails the response as `too_large` and resets the stream, never truncating. The server
takes its buffers from `conn_pool`, which it may share with HTTP/1.1: an input buffer for
the connection's life, an output buffer while it has something to write (given back before
a read that finds nothing to send), and one per buffered request with a body, for the
body, until its handler returns (at most `max_request_buffers` per connection, 4 by
default; more are refused with REFUSED_STREAM and counted in `refused_no_buffer`; a pulled
body's buffers are under "Pulled bodies"); the most one connection held is
`server_stats::buffers_peak`. A buffer need not hold a frame: the input takes
`connection::min_full_input` octets (64), the output `response_room` plus 64, and a frame
longer than the input buffer is taken in pieces (`connection::receive`'s `in_full`); one
too small closes the connection, counted in `no_buffer`. **Without memory the program
ends** (decision 0295): when a pool that doesn't grow is empty at a request for a buffer,
when the heap behind a pool, an arena, the HPACK table or a coroutine frame has nothing
more, and when a handler throws a `std::bad_alloc`. So a pool over memory of the caller
has what all connections can hold at once; `paged_buffer_pool` grows as it must. The
server takes one `resp_pool` buffer per response until its last DATA frame is written. A
handler's `forward()`ed body is sent from the retained buffer and released after. Every
read and write has a deadline (`read_timeout` while streams are open, `idle_timeout`
otherwise, `write_timeout`), always armed (decision 0093), except that a read has no
deadline while an awaited handler runs (the peer is waiting for its answer, not idle). A
request still arriving when `request_timeout` (none by default) passes bounds every read
too, and is answered 408 (`request_timeouts`). A response that waits for flow-control
window with no DATA of it sent for `window_timeout` (none by default) has its stream reset
(CANCEL) and its buffers given back (`window_timeouts`); that deadline bounds every read
too, and each DATA frame of the stream restarts it, so a long response whose window keeps
reopening is never cut. The client's preface with its SETTINGS, a request's field block to
its last CONTINUATION, and any other frame but DATA have `head_timeout` (none by default)
from their first octet: past it the connection ends with GOAWAY, whatever else it carries,
since nothing behind a frame that is not whole can be read (`timeouts`). It counts the
time in which the connection waits for octets, and not that in which it writes; and what
has arrived by then is read first. A handler with
`window_waiting(std::uint32_t, const window_wait&) noexcept` is told once each time such a
deadline starts: whether the stream's window or the connection's is closed, its credit,
the response's bytes held, and the deadline (decision 0244 amendment A4), and with
`window_waited(std::uint32_t) noexcept` once when a DATA frame of it goes again (none for
a stream reset while it waits); a handler without them costs nothing. Stopping the server
sends GOAWAY(NO_ERROR) in two steps (RFC 9113 6.8): one of 2^31-1 and a PING, then at the
PING's ACK (or after `linger` without one) one with the last stream received. Open streams
finish; one opened after the stop is refused (REFUSED_STREAM, counted in
`refused_stopping`), so the client may send it again; the connection closes when none is
left. A connection closed at once (`idle_timeout`, a broken peer) sends the final GOAWAY
alone, and one whose send failed or ran out of time sends nothing more: it would stand in
the middle of a frame. Any other connection closes once the stream has sent all that it
holds (`io::flush | io::end`; TLS's close drops the rest), within `write_timeout`: a
client that has ended its side and reads slowly still gets each answer whose handler had
finished by then.

`server_connection::run(stop)` requests every handler's stop with that.
`run(ending, stop)` gives the open requests time: at `ending` GOAWAY goes and only the
streaming handlers are stopped, whose responses may have no end of their own. With either,
no write of a streaming handler hears the stop: all that it has written by its return
arrives, its last word after the stop too. What is left of the streamed responses
`write_timeout` after the stop is reset (CANCEL, `stop_timeouts`), so a writer without an
end ends; a head that goes after the stop starts that time anew, for the whole connection,
so it may take as many times `write_timeout` as streams were open at the stop. From the
stop on a response also waits for window no longer than `write_timeout` when
`window_timeout` is zero. The awaited handlers go on until `stop`. A request whose body is
still arriving at `ending` is served too. Neither signal ends the connection: a buffered
answer goes out as slowly as its client takes it, within `write_timeout`, `read_timeout`
and `window_timeout`. A caller who has to end sooner requests `server_config::cut`, the
same as HTTP/1.1's and HTTP/3's: after the stop it ends what is still sent or waited for,
the connection with it, and every handler is told. Alone, before the stop, it wakes
nobody, but a send under way ends. A handler that does not listen to its stop holds `run`.

### Pulled bodies
A streaming or pulling handler's body goes through at most `body_buffers` (4) `conn_pool`
buffers per stream, plus one while the reader still holds the front of the first: the
stream's receive window advertised is at most four input buffers' worth (SETTINGS), the
connection's window is given back as DATA arrives, and a stream's only as the handler
reads, so a handler that stops reading holds those buffers and its sender, nothing more. A
connection's pulled bodies together hold at most its concurrent streams times
`body_buffers + 1` buffers beside its input and output buffers, the bound that
`server_stats::buffers_peak` is tested against;
`max_request_buffers` counts buffered bodies only, and refuses no pulled one. DATA that
does not fit the stream's buffers (a peer using the default 65,535-octet window before it
acknowledged a smaller one) is parked in the input buffer, counted in
`server_stats::parked`: nothing more is read from the connection until it is stored, and
after `read_timeout` its stream is reset with CANCEL (`parked_resets`). A body over
`limits.max_body` fails the reader (`invalid_argument`) and is answered 413 when the
response has not started; a body that stops arriving for `read_timeout` fails it
(`timed_out`, 408); a reset stream fails it (`connection_reset`) and drops the response;
the server's stop fails a read that waits (`canceled`). What the handler says after that
goes out: a byte, a slice, a trailer, another status, or `finish()`. One that returns
without a word is answered with 503, or reset when its head has gone, whatever it wrote
before: an echo that the stop cut has written a part, which no client may take for the
whole. A streaming response is copied into `resp_pool` buffers, one in flight at a time: a
write that fills a buffer returns once the connection has taken it, and one with
`io::write` once the connection has all that was written; it gives them to the layer
below, which may keep them until its own turn ends (TCP does, for a fuller packet). One
with `io::flush`, and `flush()`, says true once all that was written has been given to the
wire, also what left the connection before: then the handler may compute for long. Only
what the client's windows hold back stays. A flush with nothing below costs nothing, and
else, when no byte is left to send, an empty write to the stream. A slice's `write`
doesn't wait, so one with `io::flush` goes to the wire when the handler next waits. What
was written with `io::more`, the default, goes in the connection's next turn, when the
handler waits for something, and needs no flush. While handlers that are ready to run
bring more with each turn, their bytes go together, those of 17 turns at most, so that
packets are full; an answer's end, a `write` or a `flush` of any of them ends that at
once. Several tasks may write: they stand in line, and a write longer than the room left
in the buffer may have another's bytes between its parts. Its head goes out with the first
piece, so a handler that writes and then waits has sent it: with content-length only if
the handler declared one, and a throw after it resets the stream. A handler that returns
without a wait has its length, and its last DATA frame ends the stream. The head settles
the status: what was written before it goes when that has a body, whatever `status` was at
the write, and a `status` set behind it changes nothing. A response without a body (HEAD,
204, 304) has ended with its head: a write after it returns false, so a page without an
end stops. A write after `finish()` returns false too. The handler's task frame is from
`alloc::default_pool` as an awaited one's, its body_reader and response_stream in it.

An awaited handler's task frame comes from `alloc::default_pool`, not from the request's
arena: the handler may take the arena and give it back while its task still runs. The task
holds its stream's record, its request buffer and its response buffer until it ends. A
reset stream's task is stopped and its answer dropped when it ends; until then the record
stays and counts to the limit on streams, where one is configured
(`connection::stream_limit`), so that streams opened and reset do not make more handlers
run than that. So does the record of a streaming handler that works on after its response.
A new stream over the limit for that reason, though the client keeps to it, stays unread
until one has ended. When none is after 100 ms (`room_wait`), it and those after it are
refused with REFUSED_STREAM (RFC 9113 8.7, counted in `refused_no_slot`) until there is
room again. Each such handler is waited for once. The connection ends only after every
task has ended, so no task outlives what it borrows.

`serve()`'s connection task takes its frame from the `frames` given (`alloc::default_pool`
when none). The task takes the accepted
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
Every limit is a config value, and the streams have none unless one is set:
- `config::max_concurrent_streams` (default `no_limit`): any number, sent as
  SETTINGS_MAX_CONCURRENT_STREAMS and enforced; without one no such setting is sent. A
  stream is found in a tree by its ID, and what has something to send, a deadline or an
  owed WINDOW_UPDATE stands in a line of its own: a frame, a wake-up or a write looks at
  no more streams with 10,000 open than the tree is deep (`http2_streams_test` counts it).
  Three events are for every stream and go through all: a SETTINGS that changes the
  initial window, a server's GOAWAY to a client, and our own server's stop. The peer has
  the first two `walks_free` (16) times for nothing, then each for as many streams that
  have ended as are open; with `walk_unpaid` (100) open or fewer they cost it nothing.
  Past that the connection ends with ENHANCE_YOUR_CALM (`stats::walk_floods`). A server's
  connection is 1,264 bytes in its coroutine's frame, `server_connection`'s 480 and
  `connection`'s 784, and an open stream 872 from the pool, 736 of them the server's (GCC
  14, a streaming handler over io_uring's TCP stream).
- Every stream that the peer may still count as open has its frames in flight ignored
  after we reset it (RFC 9113 5.1): as many as the limit and 216 more (`resets_kept` and
  `resets_before_ping`), without a limit `resets_most` and so many more. A PING's answer
  lets the older ones go, and the newest `resets_kept` (116) stay. Priorities
  for streams that are not open are kept for `only_prioritized_most` of them.
- A client opens at most `streams_before_settings` (100) streams before the server's
  SETTINGS have said how many it may.
- `config`: no encoder table, 16384 octets of field block (HEADERS and CONTINUATION
  together; more is COMPRESSION_ERROR, counted in `oversized_blocks`), 16384 octets of
  decoded list, each field counted with 32 more (also SETTINGS_MAX_HEADER_LIST_SIZE),
  65535-octet stream windows, 1 MiB connection window, 16384-octet frames,
  32 CONTINUATION frames per block, a reset budget of 200 resets of unfinished streams,
  the peer's and those its frames make us send (CVE-2023-44487 and CVE-2025-8671; one
  earned back per stream answered in full) and 1000 control frames without progress, each
  past its bound ending the connection with ENHANCE_YOUR_CALM and a count in `stats`.
  Answers owed are bounded too: 4 PING and 4 SETTINGS acknowledgements and
  `resets_owed_bound` (16) RST_STREAM frames. At a bound, `receive()` stops before the
  next frame (`control_due`) and the server and client write the answers, flushing when
  their output is full, before they read on: the bounds count answers a peer has not read,
  so a burst of any size to a peer that reads is answered whole, and one that never reads
  stops being read. A caller that reads on without writing ends the connection
  (ENHANCE_YOUR_CALM) at the next PING or SETTINGS past its bound, or once
  `resets_before_ping` (100) RST_STREAM frames are owed.
- Frames: one coroutine per server connection (`serve_connection`), plus the frames of
  `write_all` per flush; the client's `exchange` and `close` likewise.
- Each config has a `valid()` saying what it refuses (`config::valid`: settings outside
  RFC 9113 6.5.2's ranges, a connection window under 65,535, empty budgets;
  `server_config::valid` and `client_config::valid`: also timeouts and the accept backoff
  that are not positive, a negative `request_timeout`, `window_timeout` or
  `head_timeout`, no request buffers). An invalid
  one is refused where it is used: a `connection` starts failed and writes nothing,
  `serve()` returns at once, a server connection closes its stream at once
  (`server_stats::invalid_config`), and `client::exchange` sends nothing and fails every
  response.

## Known hazards
- **A client that ends its side gives up the answers that aren't finished.** The server
  takes the end of its input for the client's leaving: handlers that still run are
  stopped, and their streams get no end. HTTP/1.1's server finishes such an answer.
- **Buffered and awaited handlers get whole bodies.** Their request body is gathered
  into one `conn_pool` buffer, and past it into the stream's arena (up to
  `limits.max_body`), before the handler runs, and their response into `resp_pool`
  buffers or a forwarded buffer before any of it goes; a handler that wants less held
  streams or pulls (above).
- **Parked DATA stalls the connection.** While a pulled body's DATA over its stream's
  buffers is parked (a peer over our window before it acknowledged our SETTINGS), the
  connection reads nothing more, so its other streams wait too, up to `read_timeout`. A
  slow reader within its window does not: its window holds its sender back.
- **Without a limit on streams one client decides how much memory its requests take.**
  Each has its records, its arena and its handler's frame, and a program without memory
  ends. `config::max_concurrent_streams` bounds it, as a host whose pools have an end sets
  it (`platforms/web-host`). Streams that are opened and reset are bounded by
  `reset_budget`, whatever the limit.
- **Handlers that do not listen to their stop hold up their client.** Where
  `max_concurrent_streams` is set, one that takes back
  as many requests as it may have, and asks for others at once, waits up to 100 ms, with
  all that it sends, and those others are then refused until a handler has ended. Such a
  handler costs its connection these 100 ms once.
- **No whole-request deadline unless one is configured.** `server_config::request_timeout`
  has no default: unset, a client that keeps a stream open and sends a frame before each
  `read_timeout` holds its request buffer (at most `max_request_buffers` per connection)
  as long as it likes. Set, the request is answered 408 at it (the web hosts set it to
  HTTP/1.1's `head_timeout` plus `body_timeout`).
- **No window deadline unless one is configured.** `server_config::window_timeout` has no
  default: unset, a client that never reopens a stream's window, and sends a frame before
  each `read_timeout`, holds that response's buffers (with rooms four, and one for each
  further task that writes) until the server's stop. Set, the stream is reset (CANCEL)
  once its response has waited that long with no DATA sent (the web hosts set it to
  HTTP/1.1's `write_timeout`).
- **No deadline for a head unless one is configured.** `server_config::head_timeout` has
  no default: unset, a client that sends an octet of a HEADERS frame before each
  `idle_timeout` keeps its connection for ever (the web hosts set it to HTTP/1.1's
  `head_timeout`).
- **A slow reader of a response is bounded per window update only.** `window_timeout`
  bounds a stall, not the whole response: a client that reopens a stream's window by a
  few octets just inside each deadline holds the response as long as it lasts, as an
  HTTP/1.1 client that takes a buffer just inside each `write_timeout` does (`http`'s
  README).

## Not supported
- TLS itself: the server runs over any byte stream, and the composition chooses it on
  ALPN "h2" (`platforms/web-host`, `examples/https`).
- Upgrade from HTTP/1.1 (`Upgrade: h2c`): removed by RFC 9113 (3.1); not offered.
- Server push (the client sends SETTINGS_ENABLE_PUSH = 0; the server never pushes).
- Extended CONNECT (RFC 8441), and CONNECT tunnels: a CONNECT request reaches the handler
  as any request.
- Trailers in a buffered handler's response (`http::response` offers none on any version);
  a streaming response's `add_trailer` sends them, after its body.
- A dynamic table in the server's encoder by default (`config::encoder_table_size` enables
  one).

## Verification

Each test and what it covers is in [`tests/README.md`](tests/README.md).
- HPACK against RFC 7541 Appendix C and the hpack-test-case corpus (`http2_hpack_test`).
- Framing: 45 frame-error cases, SETTINGS, windows at their limits, CONTINUATION, abuse
  limits, GOAWAY, malformed requests and responses, RFC 9218 ordering
  (`http2_connection_test`, `http2_priority_test`, `http2_pieces_test`); the edge cases
  other suites test, owed answers and reset streams (20 cases of `http2_edges_test`);
  prepared sets and
  heads (`http2_prepared_test`, `http2_heads_test`, `http2_prepared_refused_*`).
- The server and the client over simulated streams with partial writes and seeds (the
  twin, `http2_adapter_test`); awaited, streaming, pulling and mixed handlers, slow
  readers, deadlines and trailers (`http2_awaited_test`, `http2_streaming_test`); the end
  with two signals (7 cases of `http2_ending_test`); clients at their limit on streams,
  and a head that waits while the server is busy (9 cases of `http2_room_test`); an object
  for each request (8 cases of `http2_for_one_test`); the handler's own refusals (4 cases
  of `http2_refusal_test`); the window deadline, its wait told, and control frames before
  DATA (12 cases of `http2_window_test`); the buffers that a connection holds
  (`http2_pool_test`); bodies past the buffers, ALTSVC (7 cases of `http2_altsvc_test`),
  the written-stream hook (2 cases of `http2_told_test`); ten thousand streams of one
  connection at once, and no memory of them held after (13 cases of `http2_streams_test`),
  streams that come, end and are reset by dice (3 cases of `http2_streams_random_test`);
  which stream sends next, against a look at all of them (`http2_next_stream_test`).
- Rooms (decision 0294): http's shared suite over simulated streams, the native TCP stack
  with loss (`http2_rooms_test`, 8 cases) and io_uring's sockets
  (`http2_rooms_linux_test`); http's suite of how the last bytes get out
  (`http2_rooms_ends_test`, 33 cases), and random writers, of text too, over several
  streams, lines and stops (`http2_rooms_random_test`).
- Text written with a level, and who lets it go: 25 cases of `http2_held_test`, over a
  layer that holds what it may; what a stopped server still sends, and until when: 12
  cases of `http2_last_words_test`; what is on the wire after a flush that said true, and
  what arrives after a stop that cut the request's body: 12 cases of `http2_flushed_test`.
  `server_config::cut` against each thing that a stopped server waits for: 9 cases of
  `http2_cut_test`. A status that changes after a write: 7 cases of
  `http2_late_status_test`. Bytes that a reset or a failed send threw away: 2 cases of
  `http2_lost_test`.
- A request's body that nobody reads, and the stream and window that come back: 2 cases of
  `http2_unread_body_test`.
- h2spec 2.6.0 (146 of 146) and curl with nghttp2 on io_uring sockets (`http2_interop`,
  `http2_stream_interop`).
- Fuzz targets `http2_connection_fuzz` and `http2_hpack_fuzz`; the usage guide's examples
  (`http2_first_runs`, `http2_test_runs`, `http2_rooms_runs`). Mutations:
  `tests/mutations.json`, `tests/streams_mutations.json`.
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

The same file has a small request and its answer of 100 bytes with `next_stream()` asked
for each piece, in instructions for one request (linux-clang, `tools/perf/insn.py`,
`--iterations 2000`, 2027-01-01): 3,421 one at a time, 3,228 of 8 at once, 3,381 of 64,
3,326 of 100, 3,579 beside 99 open streams that have nothing to send and 3,727 beside
9,999: for a request `connection` doesn't look at each open stream.

`benchmarks/http2_stream_bench.cpp`: small answers of a streaming handler, as text and in
a room, with this library's client and the simulated connection in each count.
Instructions for one operation (linux-clang, `tools/perf/insn.py --iterations 2000`,
2027-01-01), which the load does not change:

| An operation | as text | in a room |
|---|---|---|
| one row of 32 bytes | 28,739 | 29,268 |
| ten rows, each a write | 31,788 | 32,334 |
| eight such streams at once | 169,934 | 174,653 |
| a hundred streams of one row at once | 1,994,704 | |
| 200 of one row, one by one, beside 99 that wait | 9,170,888 | |
| one row, asked by the protocol alone, beside no other stream | 25,047 | |
| the same beside 99 quiet event streams | 25,461 | |
| the same beside 9,999 | 25,847 | |

So a room costs a small answer 530 to 590 instructions: it is for a program that makes its
bytes in place, not for one that has them already.
