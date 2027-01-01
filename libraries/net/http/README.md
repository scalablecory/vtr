# http

Status: preview (0.4.0). HTTP/1.1 server and client; HTTP/2 is the `http2`
library (decision 0048) and HTTP/3 the `http3` library, which reuse this one's handler
types.

Names: target `vtr::http`, include `<vtr/http/...>`, namespace `vtr::http`.

HTTP client and server, intended to stand on its own on conventional operating systems.
The library depends only on `core`, `coro`, `time`, `buffer`, `pools`, `charconv`, `parse`
and the `async-io` concepts: no executor, TCP, `uring`, TLS or platform code.
[USAGE.md](USAGE.md) shows it in use.

- `vtr/http/parser.hpp` (`src/parser.cpp`): sans-I/O request head parser, chunked decoder
  (reporting the trailer section), `parse_trailers` (and, for a user agent,
  `parse_response_trailers_unfolding`, which replaces obs-fold by SP in place, RFC 9112
  5.2), `format_http_date`. Linear in input
  under any segmentation; strict framing against smuggling (see the header comment);
  limits on head size, field count, body size, chunk extensions and trailers. The byte
  scans (head terminator, line ends, field values, request target) have SIMD (SSE2 on
  x86-64, NEON on AArch64) and portable versions (`vtr/http/detail/scan.hpp`; `VTR_HTTP_NO_SIMD` forces portable), compared by a
  differential fuzz target.
- `vtr/http/request_parser.hpp` (`src/request_parser.cpp`): the request head as a `parse`
  kernel, in one pass: over one buffer, a buffer that grows, or a list of buffers cut
  anywhere (the seam iterator decides the few bytes across a cut; a token the cut splits is
  copied into the request's arena, a token in one buffer stays a view). It gives
  `head_parser`'s result and refusals for every input and every cut. The server still
  parses with `head_parser`.
- `vtr/http/prepared.hpp` (decision 0028): prepared header sets, fields validated and
  serialized once. `prepare(lambda)` and `prepare_response<status>(lambda)` run at compile
  time (the result is exactly a static byte array; an invalid field, or one the connection
  writes itself, fails to compile); `prepare_into` and `prepare_response_into` do the same
  at run time into the caller's storage. A handler passes one to `response_fields::use()`:
  the head copies the image whole, with the connection's fields and `add_field`'s after it,
  and the set's Server or Content-Type replace the connection's. `prepare_request_fields`
  builds a set for requests (Host allowed); requests use them with the client. A head
  named by a type (`head_type`: a `status` and a `fields()` function) has one image per
  program, `prepared_head<H>`; a handler lists the heads it uses as its member type
  `prepared_heads` (a `head_list`), so `http2`'s server sends the same head's HPACK image.
  The run-time head puts Content-Type right after the status line, then Server, Date and
  the handler's always fields, so a head prepared with its status and Content-Type is
  byte for byte what the connection writes without it (`default_content_type()` is the
  response's own). The fields come from a captureless lambda because the image's size must be a constant,
  which a function argument (decision 0028's sketch, `prepare({{...}})`) is not.
- `vtr/http/client.hpp`: `http::client` over any `io::byte_stream` and
  `io::timer_service`, one request at a time per connection (`pipeline.hpp` pipelines),
  kept alive when the server allows. The request head is buffered (no I/O) and sent with
  the first content: copied writes, owned leases (the head in the first one's headroom:
  one send), borrowed spans (what is buffered, the chunk framing and the caller's bytes as
  one gather write, decision 0052); Content-Length when declared or when the whole body
  was buffered, chunked otherwise; `flush()` passes `io::flush`. `begin(prepared_request)`
  takes a request line and a prepared field set (decision 0028), `add_field` adds per
  request fields. Responses are parsed strictly by `response_parser` (`parser.hpp`:
  framing by RFC 9112 6.3, a response that could be read two ways refused, 1xx skipped)
  and bodies read in pieces borrowed from the connection buffer, with trailers. Every read
  and send has a deadline, and the response head and body each have a whole deadline
  (`head_timeout`, 30 s; `body_timeout`, unbounded unless set), so a server sending a byte
  now and then is cut off. A request head over `max_request_head` (1024) is refused by
  `begin()` or `add_field()`; body bytes beyond a declared Content-Length are refused
  before any is sent (they would be a second request to the server). A failure of the
  connection breaks the client (close the stream). Fuzzed by `http_response_fuzz`.
- `vtr/http/pipeline.hpp` (decision 0052): `http::pipelined_client<Stream, Timers, Waits,
  MaxOutstanding = 8, Clock = void>`, HTTP/1.1 pipelining (RFC 9112 9.3.2) for many
  coroutines sharing one connection. `co_await begin(...)` returns a move-only `request`
  handle (write, `write_borrowed`, `flush`, `finish`, `receive`, `read`, as in
  `client`). Waiting is generic (`Waits`, a `wait_queue`: `sync::wait_list` satisfies it),
  so `http` still needs no executor. Writers serialize into one connection buffer; a
  request finished while other writers wait hands off instead of sending, until
  `batch_target` bytes or `handoff_budget` handoffs, so queued requests leave in one send.
  At most two send buffers: one in flight, one filling, the next send made by the
  coroutine whose send completes. `wait_for_flush_ready()` reserves the next send for its
  caller (the flush reservation). Borrowed bodies go in place, one gather write with what
  is buffered. Responses are taken in request order; an abandoned request's response is
  drained by the next receiver within `max_drain` and `drain_timeout`, else the
  connection is retired. Eligibility: nothing starts after a non-idempotent request until
  its final status; failed requests are never retried (`retry_safe()` says whether the
  caller may, on a new connection). `begin_options::expect_continue` sends the head alone
  and `wait_continue()` waits at most `continue_timeout` for 100 (`proceed`,
  `timed_out`: send the body anyway, or `final_response`). A final response that arrives
  while the body is still being written stops the upload (`upload_stopped()`); a chunked
  one ends with its last chunk and the connection is kept. Every failure retires the
  connection and settles every waiter with an error. With a `Clock`, each request carries
  `request_timing` (12 instants from send requested to response done; partial writes
  stamp only the requests whose bytes they carried); with `Clock = void` it adds nothing
  (`static_assert`ed sizes). Fuzzed by `http_pipeline_fuzz`.
- `vtr/http/server.hpp`: `http::connection` and `serve_connection` generic over any
  `io::byte_stream` (the transport adapter concept: simulated streams, io_uring TCP,
  native TCP) and any `io::timer_service`; `http::serve` is the accept loop over any
  `io::stream_listener`, spawning through any `spawner` (an `exec::task_scope`, the
  executor). A failed accept (`io::accept_gate`) ends the loop (stop, closed listener), is
  retried at once (a peer that aborted), waits for one of the server's connections to end
  (no descriptor free while some are open; no timer), or is waited out for
  `server_config::accept_backoff` (memory, or no descriptor with none open), counted in
  `accept_errors`; it never spins. Keep-alive, pipelining, HEAD, `Expect: 100-continue`,
  absolute head and body deadlines (slow senders cannot extend them), idle timeout,
  graceful lingering close (the input is drained into the connection's own buffer; a
  connection that finds the connection-buffer pool empty gets 503 and is counted in
  `no_buffer`), and a connection cap (a connection over it gets 503 with `Retry-After: 1`,
  written by the accept loop under `server_config::reject_timeout`). A response whose
  fields overflow the head's 512 bytes is answered with 500 and counted in
  `oversized_heads`; 204 and 304 carry no `Content-Type`. An overlong request target gets
  414, an invalid Host 400, and an absolute-form target's authority replaces Host. 204 and
  304 responses go without content or framing fields, 205 with `Content-Length: 0`. A
  handler's final status outside 200 to 599 (a 1xx is interim, and no upgrade is
  implemented for 101) is answered with 500, counted in `invalid_status`, and the
  connection closes. Pipelined responses are batched (decision 0052): a buffered response
  whose next request is already complete in the connection buffer (no body, or all of a
  Content-Length body) is held and copied in front of the next response, so a run of
  pipelined requests gets one send (`server_stats::batched`); any other send goes after
  what is held, and a next response with no room behind it is sent after it in a send of
  its own. It waits for no handler (decision 0293, item 12): when the next request's
  handler suspends, what is held is sent then, and before a streamed request's handler
  begins. When it can't be sent, that handler's stop is requested and the connection
  closes after it, without another answer. Without memory for that send the handler's stop
  is requested too; when it ends, what was held leaves with a 503 behind it, whatever the
  handler wrote, and the connection closes. Nothing is held while the server stops, nor a
  response in the pool's last buffer, which the next request needs (and has in time over a
  stream that gives a buffer back when its write completes: native TCP gives one back with
  the client's acknowledgment, so there the next request gets 503 and the close), and a
  next request refused before its handler has its error answer behind what is held (a head
  the arena's memory refuses gets its 503 in the connection buffer when the response pool
  is empty).
  Requirement-level status: `research/protocols/compliance/rfc9110.md` and `rfc9112.md`.

Three handler kinds, chosen at compile time (only the chosen one is instantiated; the
bootable web app's footprint gate forbids the streaming code), and a mixed one that picks
between two per request:
- **Buffered**, `void operator()(const request&, response&)`: the whole body in the
  connection buffer, trailers in `request::trailers()`, the response built in one buffer.
  `request::detach(retention_budget&)` keeps the body buffer past the call without a
  copy, charged its capacity to a budget the composition owns. The request head stays in
  its separate request arena; retaining the body does not retain that arena.
  `response::forward()` sends
  a detached buffer as the body without a copy, in one send with its head when the head
  fits in front of it (the room its request head left) or the body behind the head.
- **Buffered and awaited**, `operator()(const request&, response&)` returning an awaitable
  (`awaited_result`): the request as the buffered kind has it, the awaitable awaited from
  one call site (`respond_awaited`), the response held in its buffer until then and sent
  as the buffered kind's (decision 0102). `request::stop()` is the connection's stop
  joined with the peer's drop, for what the handler awaits: while the awaitable is
  pending, body or not, the connection watches the peer (`watch_peer`, one frame from the
  connection's allocator) by reading its buffer's spare room; the peer's end of stream or
  a failed read requests the stop. The watch reads body bytes into the buffer for the
  handler (it does not take them away), keeps watching while the body is incomplete, and
  a pipelined request after the body, already in the buffer or read later, ends it and
  stays for the next request; a body
  reader pauses the watch before it reads and restarts it as it returns to the handler,
  so one read is outstanding at a time. `detach()` is refused while a read is
  outstanding; a failed read leaves the buffer, and the body in it, intact. The watch's
  read stays under way while the answer goes, and is the next request's: a stream sees a
  read and a write beside each other, and one read for each such request instead of two
  and a cancel. It ends with the handler instead when a pulled body may be left, the
  handler threw or took the buffer, or the connection closes. A quiet connection then
  keeps the watch's frame too, and the first bytes of its next request are copied to the
  front of its buffer.
  `request::with_arena` gives a router the request over an arena of its own for a handler
  frame (`web`'s coroutine routes that bind the request). `web::router` with a coroutine
  route is one;
  its handler frames live in the request's arena. A `vtr::task` returned here is held by
  the connection until it completes, never elided into its frame. A **pulling** awaited
  handler (`pulling_handler`: `static constexpr bool pulls_body = true`) is called once
  the head is read, before its body: `request::streamed_body()` (`body_stream`, a
  type-erased reader with the streaming kind's `read()`) pulls the body from the
  connection buffer, so it need not fit; `body` is empty. What the handler leaves unread
  is drained after it (a client still waiting for `100 Continue` gets `Connection: close`
  instead), and a body that fails (408, 400, 413, and 400 for one the client closed before
  its end, over a throw's 500 too; or the peer gone: no answer) is answered by its status
  instead of the handler's response. `web`'s router is one when a route reads a body;
  http2's server takes the same handler.
- **Streaming**, `task<void> stream(const request_head&, auto& body, auto& out)`:
  `co_await body.read()` returns the next piece of the decoded body (borrowed until the
  next read; empty at the end, then `body.trailers()`), so bodies need not fit the buffer
  and reading is paced by the handler. `out` takes fields, an optional `content_length`
  and trailers, coalesces `write()`s into response buffers and sends each before returning
  (backpressure), chunked when no length is declared (close-delimited for HTTP/1.0), and
  `write(lease)` sends an owned buffer without a copy when it has room for chunk framing
  (the first one carries the head in its headroom when that fits: one send);
  `write_borrowed(span)` sends from the handler's memory, valid until it returns, what
  does not fit a response buffer (chunked: the size line, the bytes and the CR LF as one
  gather write, `io::write_all_gather`, which is one send on a stream with `write_gather`
  and three on one without). A response after which the connection closes goes out with
  `io::end` on its last send (over TCP the FIN rides on the last segment); a handler's
  `flush()` passes `io::flush` (sends of full buffers do not), with nothing buffered as an
  empty send behind one that TCP may still keep; `http_test` counts the
  sends per response. A write takes a level too (`write(piece, io::flush)`); without one
  it is `io::more`. `100 Continue` goes out only when the handler first reads, and not
  once the answer's head has gone, where it would be a part of the body; an unread body is
  drained (or the connection closed if the client still waits for 100). A body that fails
  (408, 413, 431, 400 for one the client closed before its end, 503; or the peer gone: no
  answer), under the handler or in that drain, gives the response up at once (`out`'s
  writes, flushes and finish return false and send nothing): the failure's status answers
  if nothing of the response went out, else the connection closes with it cut short, so a
  body not received whole is never answered with the handler's success (RFC 9112 section
  8). The status of a client gone before the body's end stands over a handler's throw. A
  body that the server's stop ends is `canceled` and fails nothing by itself: when the
  handler then writes, sets another status or calls `finish()`, its answer goes, with what
  it wrote before; when it does none of them, the response is given up, with a 503 if
  nothing of it went out. `out.stop()` is the
  token a handler waiting on a source of its own awaits with: the server's stop, and for a
  mixed handler's request (below) the peer's drop too.
- **Rooms** (decision 0294), for a streaming or mixed handler whose `stream` takes
  `http::room_stream auto& out`: `co_await out.send_room()` lends a response buffer, parts
  of it are filled in any order and written with `out.write(slice, level)`. Over HTTP/1.1
  the connection's own coroutine sends while the handler runs: what is written goes when
  the handler waits, up to a buffer's worth in one send and, without a length, as one
  chunk; a handler that never waits makes one send with its `Content-Length`. At most four
  buffers of a response are on their way, and `send_room()` waits for one of them, or
  behind other writers. It gives an empty room when nobody reads any further, and when the
  pool is empty while nothing of this response is on its way: 503, or a cut answer. A
  refused frame of the handler's own is its 500; one of the connection itself ends the
  connection without an answer, as for every handler.
- **Mixed** (`mixed_handler`, decision 0117 item 1): an awaited handler that also has
  `stream()` and `bool streams(const request_head&) const noexcept` is asked once the
  head is parsed; a request it claims takes the streaming path, the others the awaited (or
  pulling) one. While it streams a request, body or not, the connection watches the peer
  as for an awaited request (`watch_peer`), sharing the buffer's reads with its body
  reader, and its end or a failed read requests `out.stop()`. `web`'s router is one when
  its table holds an events route; a handler without `streams` compiles neither the choice
  nor the watch.

A handler with `unix_time()` (a wall clock: `std::int64_t`, or `std::optional<std::int64_t>`
empty while the clock is not set; `http::dated_handler`) gets a `Date` field on every
response it has a time for; without one, `Date` is omitted (RFC 9110 6.6.1). The Linux
web apps have one, the bootable image has one only with an NTP-disciplined clock.

Untrusted input: request heads and bodies from clients, and response heads, bodies and trailers from servers, fuzzed by its own targets (`http_parser_fuzz`, `http_request_parser_fuzz`, `http_chunked_fuzz`, `http_scan_fuzz`, `http_response_fuzz`, `http_pipeline_fuzz`)
Footprint gate: `http_footprint`, `m1_footprint_linux`, `m1_footprint_tap`, `m1_footprint_uefi`

## Files

- `include/vtr/http/parser.hpp`: the sans-I/O parsers: `head_parser` and `request_head`,
  `chunked_decoder`, `response_parser` and `response_head`, trailers, `limits`, and the
  token, reason-phrase and HTTP-date helpers.
- `include/vtr/http/request_parser.hpp`: `request_kernel`, `request_builder`,
  `request_parser`, `refusal` and the `request_sink` concept: the request head as a parse
  kernel.
- `include/vtr/http/detail/request_kernel.hpp`: the kernel's run() and one step per state
  (part of `request_parser.hpp`).
- `include/vtr/http/detail/request_builder.hpp`: the builder's per-token calls, inline in
  the kernel's pointer path (part of `request_parser.hpp`).
- `include/vtr/http/peer.hpp`: `peer_handler` and `peer_stream`: a handler callable as
  `h(rq, rs, peer)` gets the connection's remote address from both servers when the stream
  has `peer_endpoint()` (an IPv4 peer mapped); every other call is `h(rq, rs)`, unchanged.
  `peer_streaming_handler` and `detail::call_stream` do the same for the streaming kind's
  `stream(head, body, out, peer)`, in http's, http2's and http3's servers.
- `include/vtr/http/prepared.hpp`: `prepare`, `prepare_request_fields` and
  `prepare_response`: header sets validated and serialized once, at compile time where
  possible; `head_type`, `prepared_head`, `head_list`, `heads_of_t`,
  `default_content_type`.
- `include/vtr/http/server.hpp`: `connection`, `serve_connection` and `serve`: the server
  over any `io::byte_stream` and `io::timer_service`.
- `include/vtr/http/handler.hpp`: what a handler sees: `request`, `response`,
  `body_stream`, `retained` with its `retention_budget`, and the concepts of the handler
  forms (included by `server.hpp`).
- `include/vtr/http/server_config.hpp`: `server_config` and `server_stats` (included by
  `server.hpp`).
- `include/vtr/http/detail/server_head.hpp`: the connection's reads, the request head, and
  buffered and streamed requests (part of `server.hpp`).
- `include/vtr/http/detail/server_watch.hpp`: the watch for a client that goes while a
  handler runs (part of `server.hpp`).
- `include/vtr/http/detail/server_body.hpp`: the streamed request body: `read_phase` and
  `body_reader` (part of `server.hpp`).
- `include/vtr/http/detail/server_response.hpp`: the response side: `response_stream`,
  head formatting, sends and graceful close (part of `server.hpp`).
- `include/vtr/http/detail/server_rooms.hpp`: the response of a handler that takes rooms
  (`room_response`), and who waits for what in it; `detail/server_rooms_send.hpp` beside
  it: how the connection sends what such a handler wrote (parts of `server.hpp`).
- `include/vtr/http/detail/lent_room.hpp`: who owns a connection's buffer while a read
  fills it behind a request that a handler has, and the small room in which a quiet
  connection waits (part of `server.hpp`).
- `include/vtr/http/detail/server_ending.hpp`: how a connection ends: until when its sends
  may go on after the server's stop, and what its close does (part of `server.hpp`).
- `include/vtr/http/detail/server_accept.hpp`: `serve()`'s connection tasks and its
  admission, the policy of `io::accept_loop` (part of `server.hpp`).
- `include/vtr/http/client.hpp`: `client`, one request at a time on a kept-alive
  connection, with `client_config` and `prepared_request`.
- `include/vtr/http/detail/client_read.hpp`: `client::receive` and `client::read`, the
  response head, then its body piece by piece for each framing (part of `client.hpp`).
- `include/vtr/http/pipeline.hpp`: `pipelined_client`, several coroutines sharing one
  connection with requests in flight at once.
- `include/vtr/http/detail/pipeline_read.hpp`: `pipelined_client::read_head` and
  `next_piece`, the head slot's response head, then its body piece by piece (part of
  `pipeline.hpp`).
- `include/vtr/http/testing/entries.hpp`: an `alloc::arena` with storage of its own, for
  a head parsed outside a connection or a response received by a test (tests, fuzz
  targets, benchmarks).
- `include/vtr/http/detail/request_head.hpp`: the request head and chunk framing both
  clients write, so their output is the same.
- `include/vtr/http/detail/scan.hpp`: the head parser's byte scans, portable, SSE2 and
  NEON (`VTR_HTTP_NO_SIMD` selects the portable ones).
- `include/vtr/http/response_more.hpp`: `response_more`, what a response holds past its
  buffer and its inline fields (further buffers, the field and trailer lists past the
  inline ones, a long head's pieces), and the order its pieces go out in.
- `include/vtr/http/room.hpp`: `room` and `slice`: a buffer that a response lends to who
  writes it, whose parts are filled and written in any order, over HTTP/2 (decision 0294);
  and for a server the list of what was written so. `src/room.cpp`: its bodies.
- `include/vtr/http/testing/rooms.hpp`: the contract of rooms as pages and what a client
  must see of each (`run_rooms_suite`), for each version and stream that gives them; its
  bodies are in `include/vtr/http/testing/detail/rooms_impl.hpp`.
- `include/vtr/http/testing/room_ends.hpp`: how a response with rooms gets its last bytes
  out, as pages and a function for each case, for each version that gives rooms; its
  bodies are in `include/vtr/http/testing/detail/room_ends_impl.hpp`.
- `src/response.cpp`: the response's out-of-line paths: a field past `inline_fields`, a
  write past the response buffer.
- `src/response_more.cpp`: `response_more`'s bodies, every one cold.
- `src/parser.cpp`: the request head, chunked, trailer and response parsers.
- `src/authority.cpp`: `detail::same_authority`, whether a Host field and an `:authority`
  name one entity after RFC 3986 6.2's normalization; for http2 and http3 (RFC 9113
  8.3.1, RFC 9114 4.3.1), which link this one copy.
- `src/request_parser.cpp`: the request builder off the kernel's path: the special fields,
  the whole head's checks, the entries' blocks, the copy of a token cut by a seam, rebase.
- `include/vtr/http/detail/field_rules.hpp`: the field rules both request parsers apply
  (whitespace, list elements, decimal lengths, Host characters), included only by the two
  sources.

## Ownership, cancellation, allocation
Each connection takes one buffer from `conn_pool` for its whole life, or while it isn't
quiet (below), whose capacity bounds the head, and one from `resp_pool` per response (per
piece when streaming). A buffered or awaited handler's body that does not fit after its
head is gathered into the request's arena, up to `limits.max_body` (a Content-Length body
as one block of its length, a chunked one grown by doubling; memory refused: 503,
`arena_refusals`). A buffered handler sees the head and body borrowed from the connection
buffer, or the arena, for the duration of the call, unless it detaches the buffer (refused
for a gathered body, counted in the budget's `refused`: `take_arena` keeps that body with
the head); a retained buffer releases its budget charge when destroyed. A buffered
response written past its response buffer goes on into further `resp_pool` buffers, and
fields past `inline_fields` and trailers past `inline_trailers` into a block of the
response's own (`http::response_more`, `response_more.hpp`: its own arena over the request
arena's memory, made at the first need, given back when the response is sent); a write the
pool or memory refuses fails whole. Streaming pieces are borrowed until the next `read()`.

A pool that has run out refuses the connection or the response at once (503, `no_buffer`),
and never waits for a buffer to come back (decision 0124). A coroutine frame refused the
same way fails one connection, not the server: `serve()` answers a connection whose task's
frame is refused with the busy 503 (from a response buffer, else a bare close), and a
connection whose later frame is refused (a request's) is closed; both count in
`frame_refusals`. The connection task takes the accepted stream by reference and moves it
into its frame before its first suspension, which `spawner` requires (`spawn` runs the task
now), so a refused frame leaves the stream with the accept loop. `spawn_started` and
`busy_reply` are the accept loop's pieces web_host's server uses too.

**A quiet connection gives its buffer back**, when the handler has a `quiet_after()`
(`resting_handler`): once that time has passed since the last answer, or since the accept,
without a byte from the client. It waits on, until `idle_timeout`, with 256 bytes in the
small block that a read beside a handler needs too (taken now where the handler is a plain
function). When something comes it takes a buffer and moves those bytes into it. A client
that asks more often than that pays nothing; after each pause there is one read and one
cancel more. A stream with memory of its own gives that back too, if it can do without
(`resting_stream`: a `tls::stream` with room for it); while it can't, for an answer that
the client takes slowly, the connection keeps both.

The program panics when it is out of memory at such a moment, and when `conn_pool` has no
buffer. So that pool grows, or has one for each connection that `max_connections` lets in.

Coroutine frames: every frame of the server's own coroutines (the connection, each
request, reads, sends, the streaming body reader and response writer) comes from the
allocator passed to `serve` or `serve_connection` (its type a template argument, the
default pool when none is passed; the client takes one as a constructor argument); a
streaming handler's `stream()` frames are its own. Measured (`http_test` "a connection's
coroutine frames come from the allocator it is given"), with GCC 14: a connection's
first buffered request takes 10 frames (the largest 528 B) and each further one 2; the
first streaming request 14 (the largest 1104 B) and each further one 8. Clang 20 at -O2
places every coroutine awaited at once inside its caller's frame (HALO, coro's
`VTR_CORO_AWAIT_ELIDABLE`), the handler's `stream()` included: the connection's
coroutines all live in its outermost frame, and a request takes no frame from the
allocator (0 in that test; the outermost frame's size is `run`'s in `tests/frames.json`
plus the handler's). No frame holds a byte buffer
or a field table: the request head's bytes and field entries are in its arena (below).
Frames are freed as each coroutine ends,
so a connection holds at most its call depth at once. `serve()` allocates the connection's
outermost frame (which holds its state) from the resource too; `serve_connection()` uses
the default for that one.

**A connection's task may be destroyed while it reads.** That abandons the read, and the
system may write into the connection's buffer until it has ended, so the buffer goes back
to its pool only then. Declare the pools and the allocator of the frames before the
executor's backend, or run the loop until it is idle, before they go. A connection that
reads beside a handler takes one small block from that allocator for this, at the first
such read; a refusal is a refused frame.

It may not be destroyed while it writes, where the answer is sent from memory that the
connection doesn't own: what a handler gave to `write_borrowed` has to outlive the send,
and a handler with rooms gives their slices back to the pool at once, on a stream that
has neither `write_gather` nor copies. And over `tls-stream` a connection is canceled and
waited for, in place of being destroyed: that stream's own sender has to end first.

### Arenas
Every request and response has an arena. What a head needs beyond the read buffer goes
there: a copy of the head's bytes, its field entries, the trailers and their entries.
- **Server.** A request's arena is an `alloc::arena` (`libraries/core/arena`, decision
  0114) over the composition's `alloc::arena_memory`, given to `serve`,
  `serve_connection` or `connection` after the frame allocator; it must outlive every
  connection. Given none, `serve` and `serve_connection` make one of their own, its pages
  from the heap. Each connection holds one arena; a request's head, fields and what its
  handler allocates take pages from the memory as they need them, and the arena gives them
  all back when the request ends. There is no ceiling: the limits bound what a peer can
  make a request take. A handler allocates from `request::arena()` (an `alloc::arena&`; a
  streaming one from `body.arena()`), and keeps what it holds, the head with it, past the
  call with `request::take_arena(into)`, which moves the arena's pages into the handler's
  own `alloc::arena` over the same memory (the body stays in the connection buffer, see
  `detach`). A streaming handler asks with `body.take_arena(into)`, which takes effect
  when the body ends, after its trailers went into the arena (at once when there is no
  body); a body that fails, or a handler that returns or throws before the end, takes
  nothing (decision 0100 item 7). The connection records a take that took effect and reads
  nothing of the head after it: `into` may be a local, and a handler that throws after a
  take gives `on_failure` and `failure_response` an empty head. When the memory refuses a
  page (the pool and the heap both said no), the request is answered 503
  (`server_stats::arena_refusals`) and the connection closes; a head over `max_head`
  stays 431.
- **Clients.** `client::receive(arena)` and the pipelined `request::receive(arena)` (an
  `alloc::arena&` each, which must outlive the response's reads) copy the response head
  and later its trailers into the caller's arena, valid for as long as the caller keeps
  its memory (the `response_head` itself until the next `begin()`). Interim (1xx) heads
  take room in it too. A pipelined `wait_continue(arena)` that meets the final response
  parses it into its arena: give `receive` the same one. A drained (abandoned) response's
  head goes into an arena over the room of a scratch buffer from the pool, drawing on
  nothing past it: with none free, or a head it cannot hold, the connection is retired.
- **Parsing outside a connection.** The parser takes any `alloc::arena&`: one over the
  caller's room (`alloc::arena(room)`, the room `arena::header_bytes` larger than what it
  holds) refuses past it, as the server's look ahead at a pipelined request does with 16
  entries on its stack; `testing/entries.hpp` is such an arena with storage for the
  default limits, released at each use.

### Handler failures
A handler may throw anything (decision 0096 item 19). The server catches where it calls
a buffered handler or awaits an awaited or streaming one, counts the failure
(`server_stats::handler_failures`), calls the handler's `void on_failure(const
request_head&, const std::exception*) noexcept` inside the catch when it has one
(`nullptr` for a type not derived from `std::exception`; a handler without one pays
nothing), and acts after leaving the catch, so nothing suspends while the exception is
alive:

| Thrown | Response | Connection |
|---|---|---|
| By a buffered or awaited handler, or a streaming one before its head went out | what it wrote and set is discarded: `500 Internal Server Error`, `Content-Length: 0`, the server's own fields; `what()` never reaches the client | kept by the usual rules: a streamed body is drained first, and a client still waiting for `100 Continue` gets `Connection: close` |
| By a streaming handler after its head went out | none: no last chunk, or fewer bytes than its `Content-Length` | closed in good order, since that shows the cut; over HTTP/1.0 without a length, where only the close ends the body, reset when the stream is an `io::abortable_stream` (native TCP, io_uring TCP, the simulator) and closed otherwise; pipelined requests behind it are not served |

A reset can take along what the client hasn't read yet. So when whole answers went before
the cut one on the same connection, the server waits before the reset, reading and
discarding what the client still sends: for `linger`, also when the client has closed its
side; a client that reset ends it at once. A connection's first answer is reset at once
(`http_late_reset_test`).

A stream with a `void no_more_requests() noexcept` is told when this wait or an ordinary
close begins: what is read from it then is no request.

A handler of any kind may answer its failures before the head itself (decision 0105): a
member
`void failure_response(const request_head&, const std::exception*, response&) noexcept` is
called inside the catch, after `on_failure`, with the response already emptied to the 500
above; what it writes and sets goes out instead (web's error handlers and error page). It
must not throw or suspend. A streaming handler's answer is written into a response buffer,
taken after what the handler buffered went back, and sent with a `Content-Length` in place
of the stream; with no response buffer free, or an answer that forwards a body
(`response::forward`), the bare 500 stands. A failure after the head keeps the second row.
A handler without one pays nothing (`http_failure_test`).

What the server refuses itself (a request that it cannot read, one too large or too slow)
has one line of text for its body, and a connection without room none. A handler with a
member
`void refusal_response(const request_head*, std::string_view why, response&) noexcept`
writes that body, and may choose another status of 200 to 599 (`refusing_handler`): it is
given the status in the response, the server's own line, and the head, null when none
could be read. With no body from it, or a forwarded one, the server's own goes. To a HEAD
request goes no body in either case. A handler without one pays nothing
(`http_refusals_test`).

A handler with a `void response_written() noexcept` member is told after each request's
response (its own, or the server's refusal) is written whole, before the connection reads
the next request (a
host's event log ends the request when its transport has sent those bytes, decision
0244); a handler without one pays nothing.

The request's arena goes back after the catch has ended (item 21): `on_failure` may read
what the request allocated, and an exception pointing into it is destroyed first. An
arena a handler took into one of its locals is not covered: it goes back while the
exception unwinds the handler, so such an exception must not point into it. A
request the parser refuses, a body that fails to decode, and a status the handler returns
are values, never thrown. The body reader and response writer return values too (the
third row of item 19, their own stream failing, has no throw to catch yet).

## Limits and frames
`http::limits` (per server, defaults): a head budget of 8192 bytes, a decoded body of 64
KiB, 256 bytes of chunk extensions per chunk line, a trailer budget of 4096 bytes; each
also bounded by the connection buffer.

`max_head` is the head's budget, not a bound on its raw bytes alone: the head's bytes plus
one field entry (`field_entry_bytes`, the size of `http::field`) per field. There is no
field count; many small fields reach the budget sooner than few long ones. A head over it
gets 431 (a response over it fails the client's receive, 502), never truncated.
`max_trailer` is the same budget for a trailer section. The entries are not in a table of
the head's own: the parser takes the message's arena (an `alloc::arena&`, whose allocation
inlines to its bump) and puts them there in one run, counted before it allocates. To the
parser and the clients an arena whose memory refuses the copy of the head or its entries
counts the same as a head over its budget (the client's receive fails), and one that
refuses the trailers the same as a trailer section over `max_trailer`: never a truncation.
The server tells a refusal from a head over its budget by the memory's
`arena_stats::refusals` and answers it 503, not 431. The read buffer holds bytes only, so
reads fill it to its end: a head may take the whole connection buffer (and `max_head`
bounds it), and a buffered chunked body may fill what its head leaves.

A response head is built in the first 512 bytes of a response buffer
(`response::header_room`). A buffered response's longer head is formatted into its
`response_more` and sent as its own first pieces (no buffer or memory for it: 503,
counted in `response_refusals`); a streamed response's longer head gets 500 and counts
`oversized_heads`. Added fields and trailers have no count limit (`inline_fields` and
`inline_trailers` are the inline fast path); a trailer section is written into one
response buffer. A connection carries as many requests as its client sends, unless
`max_requests_per_connection` says how many: nothing that it holds grows with their
number. Allocation and frames: see "Ownership, cancellation, allocation" above.

Each config has a `valid()` saying what it refuses (`server_config::valid`,
`client_config::valid`, `pipeline_config::valid`: no head budget, a timeout or the accept backoff that is not positive, a server name with CR, LF
or NUL, no batch or send rounds). An invalid one is refused where it is used: `serve()`
returns at once, a connection closes its stream at once (`server_stats::invalid_config`),
`client::begin` returns false and `pipelined_client::begin` fails with
`invalid_argument`.

A handler with an `always_fields()` member returning a prepared set (`http::prepare`;
`fielded_handler`) gets that set on every response head after Date, error answers
included (decision 0108 item 17: the Alt-Svc announcing another version); the handler's
own fields follow it. A set that is not a response field set (a status line, Server or
Content-Type in it: `handler_fields_ok`) is refused: each connection closes its stream at
once (`server_stats::invalid_config`). It is a
compile-time choice: a server whose handler has none carries no code for it.

## Known hazards
- **Slow senders are bounded by time, not per peer.** Head, body and idle timeouts close
  a connection that stops sending, and the connection pool caps how many are open, but
  one peer may hold every connection for a timeout each. Per-peer limits are phase 12
  (decision 0022).
- **Borrowed response fields.** Response fields and trailers are views: their strings
  must live until the head is sent, and trailers until `finish()` returns. A streaming
  handler that leaves `finish()` to the server must pass storage that outlives it
  (literals, members), not its own locals.
- **The over-capacity 503 can arrive as a reset, beyond `lingering_rejections`.** A
  connection over the limit gets its 503. Up to `server_config::lingering_rejections` at
  once close gracefully in a task of their own (a frame from `frames` and a timer each,
  for up to `reject_timeout` + `linger`): FIN, then the request drained. Past that, and
  with the default of 0, the accept loop writes the 503 and closes at once; if the
  request has already arrived, that close resets the connection (RFC 9293 3.10.4), and a
  client may report the reset rather than the 503. (Found by the phase 6c review; the
  option since 2026-12-08. The web app uses 2.)
- **A slow reader of a streamed response is bounded per buffer only.** Each send has its
  own `write_timeout`, and nothing bounds the whole response: a client that takes a buffer
  just inside each timeout holds its connection and its handler for as long as the
  handler has rows to write.
- **The server's end waits for a client that doesn't take its answer.** The stop cuts no
  send: one that is under way keeps its `write_timeout`, and all later ones have one
  `write_timeout` together, from the stop, or from the first of them when none was under
  way. Then the connection lingers for `linger`. A program that doesn't wait so long
  requests `server_config::cut` some time after the stop.
- **A reset can take the answer before it along, from a client slower than `linger`.** An
  answer that only the close ends (HTTP/1.0 without a length) is cut by a reset, which
  waits `linger` for the whole answers before it on that connection. A pipelining client
  that hasn't received them by then loses their rest. The server doesn't ask its stream
  what the client has acknowledged. A coroutine frame refused to the connection itself, or
  `server_config::cut`, resets without the wait.
- **Trailers on an unflushed stream are dropped.** A streamed response finished before
  its first flush goes out with a Content-Length, so trailers added to it are not sent.
- **Pipelined receives wait in order, without their own deadline.** A `receive()` waits
  for every earlier response; each read has `read_timeout` and each head `head_timeout`,
  so a stalled server retires the connection, but a caller that holds an earlier request
  without reading it holds every later one (destroying the handle abandons it, and the
  next receiver drains it). Read a response to its empty piece to free its slot.
- **Request handles must not outlive their `pipelined_client`.** They point at it.
- **A pipelined `finish()` may send.** When it does not hand off (no writer waiting, the
  batch full, or it is the flush owner) it sends the batch and waits for that one send
  (decision 0052's deviation from "finish never waits on I/O").

## Not supported
HTTP/2 and HTTP/3, which are the `http2` and `http3` libraries; conditional and range
requests. In the client: `Expect: 100-continue` in the sequential `client` (interim
responses are skipped, not awaited; `pipelined_client` implements it), redirects, cookies,
transfer codings other than chunked, a tunnel after `CONNECT` or `101`, and connection
pooling or name resolution (the composition connects the stream).

## Verification
Each test and what it covers is in [`tests/README.md`](tests/README.md).
- The parser under every segmentation, a rejection table for framing ambiguities, and
  `request_parser` against `head_parser` (`http_test`, 14 cases of
  `http_request_parser_test`); the SIMD scans against the portable ones (`http_scan_test`).
- The server over simulated streams, by handler kind: buffered, awaited, pulling, mixed
  (19 cases of `http_mixed_test`) and streaming, bodies past one buffer (9 cases of
  `http_bodies_test`), bodies the client ends early (10 cases of `http_cut_test`), a ready
  answer in front of a handler that waits (14 cases of `http_held_test`, one over random
  pipelines), `100 Continue` (2 cases of `http_expect_test`), what a stopped server still
  sends and until when (28 cases of `http_stop_test`; 5 of `http_ending_test`, without a
  connection), how a response with rooms gets its last bytes out (29 cases of
  `http_rooms_ends_test`, the suite that `http2` runs too) and what it puts on the wire
  (17 cases of `http_rooms_test`; 4 of `http_rooms_random_test`, over random connections,
  native TCP and TLS), the same with a short pool, refused frames and a body that fails
  (16 cases of `http_rooms_short_test`, some over native TCP or TLS) and over real streams
  (2 cases of `http_rooms_streams_test`, 1 of `http_rooms_linux_test`), a cut answer
  behind a whole one (7 cases of `http_late_reset_test`, over TLS and native TCP), a
  connection destroyed while it reads (9 cases of `http_abandoned_read_test`), the read
  that outlives its request (25 cases of `http_kept_read_test`, two random; 6 of
  `http_kept_read_streams_test`, over TLS and an exchange stream, and 3 of
  `http_kept_read_linux_test`), a quiet connection without its buffer (14 cases of
  `http_quiet_test`), arenas and budgets, handler failures and refused frames.
- The client and `pipelined_client` over scripted streams and the simulator.
- Coroutine frames against `tests/frames.json` and `tests/frames_awaited.json`.
- Real peers: curl, Python and raw pipelining (`http_interop`), nginx and Python's
  http.server for the pipelined client; the M1 web app's tests on TAP and QEMU.
- Six fuzz targets; mutations in `tests/mutations.json` and `tests/pipeline_mutations.json`.
- The usage guide's examples compare their output (`http_first_runs` and four more).

## Benchmarks
`benchmarks/http_bench.cpp`, linux-clang (optimized), i7-4810MQ at 2.8 GHz, 2026-12-07
(`tools/bench/collect.py http_bench`; the round trips run the server over an in-memory
stream: parse, handler, response, flush):

| Case | Portable | SSE2 |
|---|---|---|
| find head end, 4 KiB head | 2959 ns | 381 ns |
| validate a 4 KiB field value | 4297 ns | 435 ns |
| parse a 480-byte browser head | | 763 ns (1424 ns before this phase) |
| parse a 4 KiB head (57 fields) | | 4065 ns (5607 ns before) |
| chunked decode, 64 KiB in 4 KiB chunks | 6868 ns | |
| request round trip in memory, minimal GET, keep-alive | | 334 ns |
| request round trip in memory, 480-byte browser GET, keep-alive | | 944 ns |

`benchmarks/uring_server_bench.cpp` (`http_uring_bench`): the server end to end over
io_uring loopback TCP, one keep-alive GET and its 115-byte response at a time, the client
in the same ring and loop (its cost is in both counts). 2026-12-18, i7-4810MQ, linux-clang;
wall time the median of 5 under the machine lock at a 1-minute load of 0.62 to 0.65, three
runs; instructions from `tools/perf/insn.py` (5,000 requests, load 0.68). System calls are
the ring's own counts per request, both ends together.

| Server's stream | ns per request | instructions | `io_uring_enter` | SQEs |
|---|---|---|---|---|
| `uring::tcp_stream` | 12,937 to 13,038 | 6,246.2 | 2.000 | 4.000 |
| `uring::tcp_exchange_stream` through `stream_as_byte_stream` | 13,462 to 13,778 | 6,700.2 | 2.000 | 4.000 |

Idle (`VTR_HTTP_IDLE=1`, 32 keep-alive connections waiting in their first read): both hold
one 16 KiB connection buffer and one ring slot each; the exchange stream adds 208 heap
bytes (its state) and holds no buffer-ring buffer. Through the adapter the server still
reads into its own connection buffer, so the idle drop waits for the server on the
contract natively.

Profiled 2026-12-09 against picohttpparser and llhttp (callgrind on
`benchmarks/compare/http-parser`): a tenth of the parse was `valid_host` searching the
punctuation for each character (now a table) and most of the field-value scan was its
byte-by-byte tail, values being shorter than 16 bytes (now one masked load reading into
the rest of the head). Instructions per parse fell 20%; under the machine lock at load
1.0 (fastest of 3 runs, `collect.py`) the browser head went from 674.6 to 656.7 ns and the
4 KiB head from 2862.4 to 2340.9 ns. In the comparison harness (median of 5, CPU 2):

| Request | vtr before | vtr after | picohttpparser | llhttp |
|---|---|---|---|---|
| minimal GET, 37 B | 108.5 ns | 87.7 ns | 50.0 ns | 100.9 ns |
| curl GET, 84 B | 221.1 ns | 185.6 ns | 83.9 ns | 168.0 ns |
| browser GET, 521 B | 766.5 ns | 660.8 ns | 275.3 ns | 591.2 ns |
| API POST, 261 B | 349.9 ns | 334.7 ns | 154.3 ns | 307.9 ns |

What remains is validation the others skip or defer (picohttpparser checks no field
syntax, Host or framing; llhttp no Host) and a second pass: the head's end is found first,
then each line again; the remaining hot lines are per-byte table lookups (`valid_host`, the
field-name scan).

Prepared headers and sends per response (decision 0028), 2026-12-09, same machine, median
of 5 per run, fastest of 3 runs, under the machine lock at a load average of 1.0 to 1.2;
the scan and parse rows above were 6 to 15% faster at this load (301.7 and 376.1 ns for
the SSE2 scans, 674.6 ns for the browser head, 2862.4 ns for the 4 KiB head):

| Case | ns/op |
|---|---|
| round trip, four fields added per response | 428.1 |
| round trip, four fields from a prepared response | 384.7 |
| round trip, owned body with the head in its headroom (1 send) | 534.7 |
| round trip, owned body without room for the head (2 sends) | 698.6 |
| static head image copied with the body (1 send) | 24.5 |
| static head image borrowed as its own segment (2 sends) | 20.2 |

A prepared set saves 10% of a small response's round trip; a head written into the
body's headroom saves a send and 23%. Borrowing a static head costs a second segment but
no copy, which wins only in memory (the in-memory stream's sends are free).

Compile-time heads for whole responses (`prepared_head`, `head_list`), 2026-12-15, same
machine, under the lock at a load average of 0.97 to 1.34 (`collect.py --ab`, alternating
five runs of the code before and after the change, fastest kept, Clang 20): a minimal
keep-alive GET's round trip takes 471.9 ns before the change, 474.9 ns after it with a
head built at run time, and 445.5 ns when the handler's head is prepared: 6.2% less per
request. Every other case is within 2% of its value before the change.

The pipelined client (`http_pipeline_bench`), 2026-12-16, same machine, linux-clang
(clang 20, optimized), under the measurement lock on a quiet machine (1-minute load 0.77
to 1.08, no other work), `tools/bench/collect.py --runs 5 http_pipeline_bench`, fastest
median of five, per request: sequential, one request at a time (a send each), 498.7 ns;
pipelined from one coroutine (a send each), 794.8 ns; eight coroutines pipelining on one
connection (batched sends), 691.4 ns.

The header collection from an arena, before and after, 2026-12-16, same machine,
linux-clang, under the measurement lock on a quiet machine (1-minute load 0.92 to 1.14),
`tools/bench/collect.py --runs 5 --ab` of `http_bench` built at each commit and its
parent, fastest median of five:

| Commit | browser head (ns) | 4 KiB head (ns) | minimal GET round trip (ns) |
|---|---|---|---|
| before 6b11b45b (field entries from an arena in the read buffer) | 641.9 | 2,342 | 381.2 |
| 6b11b45b | 644.8 | 2,614 | 383.6 |
| before d5389ca0 (caller-specified arenas) | 645.3 | 2,615 | 384.0 |
| d5389ca0 | 895.1 | 5,285 | 425.0 |
| today (d6462da4), in a run against the build before 6b11b45b | 871.2 | 5,163 | 474.4 |

The read-buffer arena cost the 4 KiB head 11.6% and the browser head nothing; the
caller-specified arenas cost the browser head 39% and the 4 KiB head 102% (the round trip
of a 480-byte browser GET 27%). 6b11b45b's parse cases make a span arena per parse, as a
connection does per request; d5389ca0 left `http_bench`'s source unchanged, so its rise
is the library's. Today's build is still 36% (browser head) and 120% (4 KiB head) over
the build before both, and every round trip 13 to 32% over it (the parse and scan rows
of the first table above predate all three runs).

Where that cost went, by instruction count, 2026-12-16: `tools/perf/insn.py --by-function`
(callgrind; 2,000 iterations less a run of none, so a count the load does not change) on
`http_bench` built with linux-clang at each commit, the older ones with today's harness
(`bench.hpp`'s `--iterations`) copied in. Instructions per operation:

| Build | browser head | 4 KiB head | minimal GET round trip | browser GET round trip |
|---|---|---|---|---|
| before 6b11b45b | 5,573 | 23,328 | 2,748 | 7,404 |
| before d5389ca0 | 6,232 | 27,243 | 2,837 | 8,113 |
| d5389ca0 | 7,600 | 43,970 | 3,075 | 9,650 |
| main (87d7f19a) | 7,628 | 44,087 | 3,370 | 9,966 |
| after this change | 5,689 | 23,973 | 3,352 | 8,029 |

All of the parse's growth was in `head_parser::parse_head`. d5389ca0 sizes a head's field
entries as one run, counting its lines first (`field_lines`), and that count was a byte
loop Clang left scalar: 19,234 of the 4 KiB head's 44,087 instructions. Since 6b11b45b
Clang had also inlined the SSE2 field-value scan into the field loop, where its bounds
checks took 40% more instructions than out of line. The count is now a SIMD scan
(`detail::count_lf`, per-byte counters summed every 255 blocks) and the value scan stays
out of line: the parses are 2.1% (browser) and 2.8% (4 KiB) over the build before both
arenas; the arena then cost one erased call (27 instructions) a parse, which the parser
over `alloc::arena&` (below) removes. In wall time (`collect.py --runs 5 --ab` under the
lock, 1-minute load 1.12 to 1.98, another worker's builds beside it), the browser head
parses in 622.6 ns against 641.6 before both arenas and 876.9 on main, the 4 KiB head in
2,407 against 2,343 and 5,185; the browser GET's round trip takes 1,008 ns against 970 and
1,265.

The round trips keep the rest: the server lent each request an arena (acquired from and
given back to its arena source, about 80 instructions) and copied the head into it, about
240 instructions a minimal request at d5389ca0; the commits after it (the handler
boundary, awaited and pulling handlers, prepared heads) add 295 more on main. Those are
not recovered yet (phase 13k). hello_web grows by 380 bytes on kvm-x86_64 and 124 on
qemu-aarch64 (`footprint.py diff --symbols` against main: `field_lines` with the SIMD
count, the value scan's own copy).

Requests over `alloc::arena` (decision 0114, 2026-12-16), instructions per round trip
under callgrind (`tools/perf/insn.py http_bench --filter CASE --base`, linux-clang, 10,000
iterations), against the arena sources at 033c1dc0. The server's own `arena_memory` (heap
pages of 4 KiB, one spare kept) is what these cases use: each request's first allocation
takes the spare page (`allocate_slow`, 51 instructions) and the request's end makes it the
spare again (`release`, 42), where the block arenas took and gave one default-pool block
(78 instructions with their adapters). The four-fields-added case's +32 is a `memset` the
connection now calls per request (36 instructions under `__memset_avx2_unaligned_erms`
from the connection's frame, none at 033c1dc0), less 30 in the connection's own code: a
change in how Clang clears the response's fields, not the arena's paths. Wall time is not
taken yet.

| Case | Before | After |
|---|---|---|
| round trip, four fields added per response | 3,693.2 | 3,725.2 (+0.9%) |
| round trip, four fields from a prepared response | 3,179.2 | 3,176.2 (-0.1%) |
| round trip, owned body with the head in its headroom (1 send) | 3,816.2 | 3,799.2 (-0.4%) |
| round trip, owned body without room for the head (2 sends) | 5,145.2 | 5,128.2 (-0.3%) |
| round trip, eight pipelined GETs per read (per response) | 3,872.6 | 3,873.0 (+0.0%) |
| request round trip in memory, minimal GET, keep-alive | 6,475.3 | 6,469.4 (-0.1%) |
| request round trip in memory, minimal GET, keep-alive, prepared head | 3,124.2 | 3,121.2 (-0.1%) |
| request round trip in memory, 480-byte browser GET, keep-alive | 8,026.2 | 8,025.2 (-0.0%) |

The parser and clients over `alloc::arena&` (decision 0114 item 9.5, 2026-12-17), the same
method against 98ffd4cf (where the parser took allocators' erased arena reference, which
the server's `alloc::arena` converted to). The erased call (27 instructions a parse, 19 to
24 per round trip) is gone: the entries' allocation is the inline bump. The parse cases
now take one arena over a room, rewound after each parse (`rewind`, 53), where they made a
span arena per parse (three stores) and called through the reference (27). Less the
benchmark's own loop and arena handling, the browser head's parse is 5,635 against 5,628
(+7) and the 4 KiB head's 24,023 against 23,913 (+110): `parse_head` itself is 3,086
against 3,081 and 13,085 against 12,977. The 4 KiB head's +108 is about two instructions a
field in the field loop, two more stack spills an iteration in Clang's register allocation
of `parse_head` once the bump and its slow-path call are inlined there (an open item in
phase 12g); taking the entries out of line (`take_entries` not inlined, 13,184) or the
field loop out of line (13,305) cost more. The pipelined case's look ahead at the next
request parses into an arena over 16 entries on the stack (its constructor 28, its release
about 29 on `release()`'s short path for a room held alone).

| Case | Before | After |
|---|---|---|
| parse a 480-byte browser request head | 5,688.1 | 5,722.2 (+0.6%) |
| parse a 4 KiB request head | 23,972.2 | 24,109.2 (+0.6%) |
| round trip, four fields added per response | 3,691.2 | 3,658.2 (-0.9%) |
| round trip, four fields from a prepared response | 3,194.2 | 3,161.2 (-1.0%) |
| round trip, owned body with the head in its headroom (1 send) | 3,729.2 | 3,696.2 (-0.9%) |
| round trip, owned body without room for the head (2 sends) | 5,028.2 | 4,995.2 (-0.7%) |
| round trip, eight pipelined GETs per read (per response) | 3,891.9 | 3,888.7 (-0.1%) |
| request round trip in memory, minimal GET, keep-alive | 6,505.3 | 6,439.3 (-1.0%) |
| request round trip in memory, minimal GET, keep-alive, prepared head | 3,139.2 | 3,106.2 (-1.1%) |
| request round trip in memory, 480-byte browser GET, keep-alive | 8,043.2 | 8,018.2 (-0.3%) |

2027-01-01, AMD Ryzen 9 5950X, linux-clang, instructions per request (`tools/perf/insn.py
build/linux-clang/vtr/http/http_bench --filter "round trip"`, which no load changes): a
streaming handler's answer of 16 bytes is 4,002.2 as text and 4,771.2 in a room, one send
each.

The NEON scans (2026-12-09) have no numbers yet: qemu-user emulates them, which says
nothing about an Arm core; the phase-14 Arm hosts measure them (`http_bench` on AArch64).

2026-12-08, same machine at a load average of about 3, the committed code against this
change, interleaved runs (phase 6c section 5):

| Case | Before | After |
|---|---|---|
| chunked decode, 64 KiB in 4 KiB chunks (includes copying the 64 KiB input) | 6340 ns | 5750 ns |
| request round trip in memory, minimal GET, keep-alive | 368 ns | 373 ns |

Phase 7 cases (decision 0028 and the buffering item), timings pending: the development
machine was shared with another workload on 2026-12-08, so no numbers are recorded yet.
Each case checks its sends per response (a wrong count traps), which do not depend on load:
four fields added per response or from a prepared response (one send each); a streamed
owned body with room for the head in front of it (one send) or without (two); a static
head image copied in with the body (one send) or borrowed as its own segment (two, the
decision 0028 alternative, measured here at the stream and not made the default).

Chunked data moves with `memmove` (it went a byte at a time). The response head is
formatted by one function for counting and writing (`format_head`); writing it straight
into the headroom in two passes measured no faster than one pass and a copy, so it is one
pass. Reads take one deadline per phase (idle wait, head, body, linger), armed at the
first read that needs it, instead of one per read: `http_test` "a request in many pieces
arms one timer per phase, not one per read" counts 6 arms for a request in 30 pieces
where there were 33. The round-trip benchmark's timers are free (`still_timers`), so it
shows only the cost of the phase objects (5 ns, after keeping them out of the coroutine
frames where no read needs them), not the heap operations saved.

The parse speedup came first from not zeroing the 2 KiB field array of `request_head` on
every parse (it is now left uninitialized; only stored entries are read), then from the
scans, a table for token characters, a single pass for name and colon, and comparing
field names only when the length matches a framing field. A scratch probe with 12 extra
fields measured 1351 ns before and 541 ns after (1105 ns with `VTR_HTTP_NO_SIMD`).

Pipelining (decision 0052), not yet measured: the development machine was shared with
other builds. `http_pipeline_bench` runs the sequential client and the pipelined one with
one and with eight coroutines over an in-memory stream whose operations complete on the
executor's next turn, and checks the sends per request (one each for the first two, fewer
than one for eight coroutines); `http_bench` "eight pipelined GETs per read" checks the
server's one send per eight responses. The interop test reports 60 requests from eight
coroutines over loopback in 24 sends to Python's http.server and 18 to the vtr server
(a count, not a timing; it varies with scheduling).

`request_parser` against `head_parser`, 2026-12-18, same machine, linux-clang (clang 20,
optimized), on the browser head (456 bytes, whatever the case's name says). Split: cut in
two at each offset in turn and the mean over all 457 offsets; `head_parser` is fed the
first part and then the whole (a growing buffer), `request_parser` two buffers that are not
adjacent in memory (a seam). Instructions from `tools/perf/insn.py` (callgrind, 4,570
iterations, ten passes over the offsets); wall time the fastest of three runs of
`http_bench --iterations 457000 --repeat 5` (median of five each) under the measurement
lock at a 1-minute load of 0.86 to 0.87:

| Case | `head_parser` | `request_parser` | change |
|---|---|---|---|
| whole, instructions | 5,713.3 | 5,620.3 | -1.6% |
| split at each offset, instructions | 5,828.8 | 6,039.7 | +3.6% |
| whole, ns | 634.2 | 574.8 | -9.4% |
| split at each offset, ns | 700.6 | 672.5 | -4.0% |

Where the split's 419 extra instructions go (`--by-function`, against the whole parse):
`run_segments` (96 a head), the kernel's `run()` called twice (62 more) and its value and
name steps (74 and 16 more: a token ended by the buffer, not its delimiter), and the copy
of the token the cut splits into the arena (`join_copy` 62, `memcpy`); the seam iterator's
own instantiation runs for 13.
