# http

Status: preview (0.4.0). HTTP/1.1 server and client; HTTP/2 is the `http2`
library (decision 0048), which reuses this one's handler types; HTTP/3 in Phase 11.

Names: target `vtr::http`, include `<vtr/http/...>`, namespace `vtr::http`.

HTTP client and server, intended to stand on its own on conventional operating systems. The
library depends only on `core`, `coro`, `time`, `buffer`, `pools`, `charconv`, `parse` and the
`async-io` concepts: no executor, TCP, `uring`, TLS or platform code.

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
  one gather write, decision 0052); Content-Length when declared or when the whole body was buffered,
  chunked otherwise; `flush()` passes `write_option::flush`. `begin(prepared_request)`
  takes a request line and a prepared field set (decision 0028), `add_field` adds per
  request fields. Responses are parsed strictly by `response_parser` (`parser.hpp`:
  framing by RFC 9112 6.3, a response that could be read two ways refused, 1xx skipped)
  and bodies read in pieces borrowed from the connection buffer, with trailers. Every
  read and send has a deadline, and the response head and body each have a whole
  deadline (`head_timeout`, 30 s; `body_timeout`, unbounded unless set), so a server
  sending a byte now and then is cut off. A request head over `max_request_head` (1024)
  is refused by `begin()` or `add_field()`; body bytes beyond a declared Content-Length
  are refused before any is sent (they would be a second request to the server). A
  failure of the connection breaks the client (close the stream). Fuzzed by
  `http_response_fuzz`.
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
  `io::byte_stream` (the transport adapter concept: simulated streams, io_uring TCP, native
  TCP) and any `io::timer_service`; `http::serve` is the accept loop over any
  `io::stream_listener`, spawning through any `spawner` (an `exec::task_scope`, the
  executor). A failed accept ends the loop (stop, closed listener), is retried at once (a
  peer that aborted) or is waited out for `server_config::accept_backoff` (a resource
  failure), counted in `accept_errors`; it never spins. Keep-alive, pipelining, HEAD, `Expect: 100-continue`, absolute head and body
  deadlines (slow senders cannot extend them), idle timeout, graceful lingering close (the
  input is drained into the connection's own buffer; a connection that finds the
  connection-buffer pool empty gets 503 and is counted in `no_buffer`), and a
  connection cap (a connection over it gets 503 with `Retry-After: 1`, written by the accept
  loop under `server_config::reject_timeout`). A response whose fields overflow the head's
  512 bytes is answered with 500 and counted in `oversized_heads`; 204 and 304 carry
  no `Content-Type`. An overlong request target gets 414, an invalid Host 400, and an
  absolute-form target's authority replaces Host. 204 and 304 responses go without
  content or framing fields, 205 with `Content-Length: 0`. A handler's final status
  outside 200 to 599 (a 1xx is interim, and no upgrade is implemented for 101) is answered
  with 500, counted in `invalid_status`, and the connection closes. Pipelined responses are
  batched (decision 0052): a buffered response whose next request is already complete in
  the connection buffer (no body, or all of a Content-Length body) is held and copied in
  front of the next response, so a run of pipelined requests gets one send
  (`server_stats::batched`); any other send goes after what is held, and a next response
  with no room behind it is sent after it in a send of its own. Nothing is held while the
  server stops, and every end of the next request sends what is held: in front of its
  response, or in front of its error answer (a head the arena's memory refuses gets its
  503 in the connection buffer when the response pool is empty), or alone before the
  close when that request has nothing of its own to send (a streamed response that
  `abort()`s, or finds no response buffer, before its head). Requirement-level status:
  `research/protocols/compliance/rfc9110.md` and `rfc9112.md`.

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
- **Buffered and awaited**, `operator()(const request&, response&)` returning an
  awaitable (`awaited_result`): the request as the buffered kind has it, the awaitable
  awaited from one call site (`respond_awaited`), the response held in its buffer until
  then and sent as the buffered kind's (decision 0102). `request::stop()` is the
  connection's stop joined with the peer's drop, for what the handler awaits: while the
  awaitable of a request without a body is pending, the connection reads its buffer's
  spare room (`watch_peer`, one frame from the connection's allocator), and the peer's
  end of stream or a failed read requests the stop; data (a pipelined request) ends the
  watch and is kept for the next request; `detach()` is refused meanwhile. A request with
  a body is not watched (a failed read would give its buffer, and the body, back).
  `request::with_arena` gives a router the request over an arena of its own for a
  handler frame (`web`'s coroutine routes that bind the request). `web::router` with a coroutine route is one;
  its handler frames live in the request's arena. A `vtr::task` returned here is held by
  the connection until it completes, never elided into its frame.
  A **pulling** awaited handler (`pulling_handler`: `static constexpr bool pulls_body =
  true`) is called once the head is read, before its body: `request::streamed_body()`
  (`body_stream`, a type-erased reader with the streaming kind's `read()`) pulls the
  body from the connection buffer, so it need not fit; `body` is empty. What the handler
  leaves unread is drained after it (a client still waiting for `100 Continue` gets
  `Connection: close` instead), and a body that fails (408, 400, 413; or the peer gone:
  no answer) is answered by its status instead of the handler's response. `web`'s router
  is one when a route reads a body; http2's server takes the same handler.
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
  gather write, `io::write_all_gather`, which is one send on a stream with
  `write_gather` and three on one without). A response after which the connection closes goes out with the write
  option `flush_and_shutdown_write` on its last send (decision 0027: over TCP the FIN
  rides on the last segment); a handler's `flush()` passes `write_option::flush` (sends
  of full buffers do not); `http_test` counts the sends per response.
  `100 Continue` goes out only when the handler first reads; an unread body is drained
  (or the connection closed if the client still waits for 100).
  `out.stop()` is the token a handler waiting on a source of its own awaits with: the
  server's stop, and for a mixed handler's request (below) the peer's drop too.
- **Mixed** (`mixed_handler`, decision 0117 item 1): an awaited handler that also has
  `stream()` and `bool streams(const request_head&) const noexcept` is asked once the
  head is parsed; a request it claims takes the streaming path, the others the awaited (or
  pulling) one. While it streams a request without a body, the connection watches the
  peer as for an awaited request (`watch_peer`), and its end or a failed read requests
  `out.stop()`. `web`'s router is one when its table holds an events route; a handler
  without `streams` compiles neither the choice nor the watch.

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
- `include/vtr/http/sources.hpp`: `http_sources`, the capability of a stream whose
  connection waits for its buffers, with `http_storage_source`, `source_state` and the
  deadlines each wait has (included by `server.hpp`).
- `include/vtr/http/source_stream.hpp`: `source_stream`, `source_listener`,
  `serve_connection_sources` and `serve_sources`, which select the waiting.
- `include/vtr/http/detail/server_sources.hpp`: the connection's waits for a buffer and
  the awaited handler's stop with a deadline (part of `server.hpp`).
- `include/vtr/http/detail/server_head.hpp`: the connection's reads, the request head, and
  buffered and streamed requests (part of `server.hpp`).
- `include/vtr/http/detail/server_body.hpp`: the streamed request body: `read_phase` and
  `body_reader` (part of `server.hpp`).
- `include/vtr/http/detail/server_response.hpp`: the response side: `response_stream`,
  head formatting, sends and graceful close (part of `server.hpp`).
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
- `src/parser.cpp`: the request head, chunked, trailer and response parsers.
- `src/request_parser.cpp`: the request builder off the kernel's path: the special fields,
  the whole head's checks, the entries' blocks, the copy of a token cut by a seam, rebase.
- `include/vtr/http/detail/field_rules.hpp`: the field rules both request parsers apply
  (whitespace, list elements, decimal lengths, Host characters), included only by the two
  sources.

## Ownership, cancellation, allocation
Each connection takes one buffer from `conn_pool` for its whole life (its capacity bounds
the head, plus the body for buffered handlers) and one from `resp_pool` per response (per
piece when streaming). A buffered handler sees the head and body borrowed from the
connection buffer for the duration of the call, unless it detaches the buffer; a retained
buffer releases its budget charge when destroyed. Streaming pieces are borrowed until the
next `read()`.

A pool that has run out refuses the connection or the response at once (503, `no_buffer`),
unless the stream carries the pools' sources (`vtr/http/sources.hpp`, decision 0122):
`source_listener` with `serve_sources`, or `source_stream` with `serve_connection_sources`.
The connection then waits, without trying again until a buffer or memory comes back:
- for its request buffer until `idle_timeout` from its start, which the first byte shares;
- for a buffered or awaited response until `write_timeout`, which the handler (its
  `request::stop()` included) and the sends share;
- for each streaming write, flush or finish until a `write_timeout` its sends share.

A pipelined response held to leave with the next one keeps a time of its own: it shares the
next one's send only while that has its whole `write_timeout` (within a millisecond), and is
otherwise sent first, for up to a `write_timeout` from there. The next one's deadline runs on
meanwhile. A response past its own deadline is dropped, whatever follows it. Bytes the stream
has accepted by the deadline or the stop count as sent; their buffer comes back when the
stream lets go of it.

A wait that runs out closes the connection without a response, counted in `timeouts`; the
server's stop ends it too. A source that throws `out_of_space` or `io_failure` is a refusal
as an empty pool is without sources; what else it throws leaves the connection. `detach()`,
error responses, 100 Continue, the over-capacity 503 and the closing linger never wait.
The sources, with their pools, signals and queues, outlive the listener, its connections
and every retained request, on one core. A pool passed beside a source that is not its
provider panics; a stream with only part of the capability does not compile.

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
| By a streaming handler after its head went out | none: no last chunk | reset when the stream is an `io::abortable_stream` (native TCP, io_uring TCP, the simulator), closed otherwise; pipelined requests behind it are not served |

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

A response head is built in the
first 512 bytes of a response buffer (`response::header_room`: a longer one gets 500 and
counts `oversized_heads`), with at most 8 extra fields and 4 trailers. 1000 requests per
connection (`max_requests_per_connection`). Allocation and frames: see "Ownership,
cancellation, allocation" above.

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
- **Trailers on an unflushed stream are dropped.** A streamed response finished before
  its first flush goes out with a Content-Length, so trailers added to it are not sent.
- **Pipelined receives wait in order, without their own deadline.** A `receive()` waits
  for every earlier response; each read has `read_timeout` and each head `head_timeout`,
  so a stalled server retires the connection, but a caller that holds an earlier request
  without reading it holds every later one (destroying the handle abandons it, and the
  next receiver drains it). Read a response to its empty piece to free its slot.
- **A connection waiting for its request buffer does not read.** With sources, a peer that
  closes meanwhile is noticed only when the wait ends, at most `idle_timeout` later; its
  place among `max_connections` is taken until then.
- **A buffered handler is not interrupted.** With sources its response shares
  `write_timeout` with the wait before it, but a synchronous handler that overruns is only
  found out after it returns: the response is dropped and the connection closes.
- **A pulled body is read inside the response's time.** With sources, a pulling handler's
  buffer wait, body reads and answer share one `write_timeout` from the end of the request
  head. A slow upload within `body_timeout` can use it up: the read still succeeds, but the
  answer is dropped (a 408 for the body too) and the connection closes. Set `write_timeout`
  for the longest upload, or use a streaming handler, whose reads only `body_timeout` bounds.
- **A handler's own leases can starve its write.** With sources, a streaming handler that
  holds the response pool's last buffers while it writes waits for itself, until the
  write's deadline.
- **Request handles must not outlive their `pipelined_client`.** They point at it.
- **A pipelined `finish()` may send.** When it does not hand off (no writer waiting, the
  batch full, or it is the flush owner) it sends the batch and waits for that one send
  (decision 0052's deviation from "finish never waits on I/O").

## Not supported
HTTP/2 and HTTP/3 (phase 11), conditional and range requests. In the client: `Expect:
100-continue` in the sequential `client` (interim responses are skipped, not awaited;
`pipelined_client` implements it), redirects, cookies,
transfer codings other than chunked, a tunnel after `CONNECT` or `101`, and connection
pooling or name resolution (the composition connects the stream).

## Verification
- `tests/http_test.cpp`: parser under every segmentation, a rejection table for framing
  ambiguities and malformed heads, chunked decoding, trailers, the date format, and the
  server over simulated streams: pipelining, chunked uploads in 3-byte segments,
  smuggling, slowloris 408, idle close, 100-continue, 413 and 431, trailers, Date only
  with a wall clock, detach and forward against a budget, streamed uploads of 100 KB
  through a 16 KiB buffer (length and chunked with trailers), streamed responses (chunked
  with trailers, declared length, HTTP/1.0, HEAD), unread bodies drained, lazy
  100-continue, one buffer held under a slow handler, zero-copy lease writes, and
  pipelined responses held and sent together (not when the next request is incomplete).
- `tests/http_scan_test.cpp` (`http_scan_test`): the scans against their portable versions
  at every alignment, and the line count past the 255 blocks its SIMD counters hold.
- `tests/http_request_parser_test.cpp` (`http_request_parser_test`, 14 cases):
  `request_parser` against `head_parser` (`fuzz/request_oracle.hpp`) on well-formed heads,
  each refusal, the order of refusals, the entries' room and the parser fuzz corpus, whole
  and in every two-way split (three-way for the short ones) and a byte per buffer; and the
  copies of tokens cut by seams, views of adjacent pieces, rebase, the entries' moves and
  a growing buffer. `http_request_parser_fuzz` is the same comparison on fuzzed input.
- `http_frames`: each server coroutine's frame against its budget in `tests/frames.json`
  (`tools/frames/frames.py check` on `http_test`'s DWARF; linux-gcc and linux-clang);
  `http_frames_awaited` the same for the awaited kind (`tests/frames_awaited.json`), and
  `http_frames_sources` for a connection that waits for its buffers
  (`tests/frames_sources.json`, over `http_sources_test`).
- `tests/http_awaited_test.cpp` (`http_awaited_test`): the awaited kind: the response sent
  only when the awaitable completes, its throw a 500 before the head, pipelining, no
  response buffer (503), frames from the allocator given; the peer watch: a half-close or
  a reset stops the handler, a request with a body is not watched, `detach()` refused
  while watched.
- `tests/http_mixed_test.cpp` (`http_mixed_test`, 11 cases): the mixed kind: requests
  served by the kind `streams(head)` picks, pipelined in order; a held awaited response
  sent before the close of the streamed request behind it that aborts (with nothing
  buffered, a write buffered, or a status of 600) or finds no response buffer; a streamed
  status outside 200 to 599 left unfinished answered 500, with and without a held response
  in front and a buffered write, in the connection buffer when the response pool is empty,
  and in place of a failed body's status, and ignored once the head went out; a streamed
  request's `out.stop()` requested at the peer's half-close, its reset and the server's
  stop; a streamed request with a body not watched.
- `tests/http_pulled_test.cpp` (`http_pulled_test`): the pulling kind: a body many times
  the connection buffer (length and chunked), a slow reader, an unread body drained and
  the next request served, 413 mid-body and before the call, the peer closing mid-body,
  408, and 100-continue sent only when the handler reads.
- `tests/http_heads_test.cpp` (`http_heads_test`): a head type's image, and a head
  prepared with its status line and Content-Type sent byte for byte as the head written
  without it (with content and without).
- `tests/http_always_fields_test.cpp` (`http_always_fields_test`): a handler's
  `always_fields` on its head, an error answer's and the parser's refusal's, and the sets
  a connection refuses.
- `tests/http_entries_test.cpp` (`http_entries_test`): the head and trailer budgets with
  their entries, and the arenas: pages taken and given back per request, taken past the
  connection, given back early (a HEAD's method read before the handler; on_failure, and a
  streaming handler's failure_response, given an empty head after a take, also when the
  handler allocated from the request's arena again, by a streaming take at once or at the
  body's end, and only for the request that took), the memory refusing at each allocation
  site (503; the client and pipelined client fail their receive), a pipelined head refused
  behind a held response with the response pool empty (the held response, then the 503 in
  the connection buffer), a memory that refuses everything (503), a head over `max_head`
  still 431, given back only after a handler's catch, a streaming handler's take at the
  body's end (none when the body fails or the handler leaves first); reads to the buffer's
  end and a chunked body that fills it.
- `tests/http_failure_test.cpp` (`http_failure_test`): the handler-failure table above
  over simulated streams, with and without `abort()`, and a streaming handler's
  `failure_response` (before the head and not after; a HEAD; after a failed body; the
  buffer its unsent response held, none free, and a forwarded answer: the bare 500
  stands); the native stack and io_uring in `tests/integration/http_failure_test.cpp`, the
  in-tree runtime on QEMU (five connections failing at once within the four-slot exception
  pool) in `tests/freestanding/http_exceptions.cpp`.
- `tests/http_sources_test.cpp`, `tests/http_sources_stream_test.cpp`,
  `tests/http_sources_held_test.cpp` and `tests/http_sources_kinds_test.cpp`
  (`http_sources_test`, 65 cases): a connection waiting for its buffers over simulated
  streams, with fixed pools and with paged ones whose allocator refuses: no try while it
  waits, recovery with and without a lease alive, each deadline and what shares it, the
  server's stop, a peer gone meanwhile, two connections with one stopped, late buffers
  given back, a held pipelined response and the time it keeps beside an overrunning or
  overdue next one, bytes accepted (whole, in part, still held by the stream) at the
  deadline or the stop, detached requests, sources that fail (503, then the next connection
  served), the refusal over the connection limit, which never waits, and the panics;
  buffered, awaited, pulling, mixed and streaming handlers.
  `http_sources_refused_0` to `_5` (`tests/http_sources_refused.cpp`): a stream with part
  of the capability does not compile. `tests/http_sources_transport_test.cpp`
  (`http_sources_transport_test`, 7 cases): the same waits on the native stack and on
  io_uring. `tests/freestanding/http_sources_probe.cpp` compiles the waiting server for the
  no-OS targets, 32-bit ones included; it is not run there. Mutations:
  `tests/mutations.json`; three survive by design: repeated deadline checks that an
  earlier one makes unreachable in these tests.
- `tests/http_client_test.cpp` (`http_client_test`): the sequential client against the
  server and scripted responses, and each config's `valid()` with its refusal where the
  config is used (the accept loop, a connection, `begin`).
- `tests/http_pipeline_test.cpp` (`http_pipeline_test`): `pipelined_client` over a scripted
  stream (`io::testing::scripted_stream`: each write completed, cut short or failed by
  the test) and the simulator: batching, budgets, the second buffer, borrowed bodies in
  place, backpressure (two buffers, one send), the flush reservation (and its canceled
  wait), partial writes and their timing stamps, abandoned and cut-short responses,
  Connection: close, eligibility after a non-idempotent request, MaxOutstanding,
  Expect: 100-continue accepted once or twice, refused, never answered and late, an
  early 413 stopping a chunked upload, no buffer, failing streams and sends, excess body
  bytes, an invalid config refused, and a simulated twin against the vtr server.
  Mutations: `tests/pipeline_mutations.json` and `tests/mutations.json` (the configs'
  `valid()`, the head budget, the arenas' checks, the handler boundary;
  `tools/mutate.py --spec`). One boundary mutant survives, by design: the explicit close
  of a stream without `abort()`, which the stream's destruction right after repeats.
- `http_pipeline_fuzz`: the pipelined receive side over fuzzed response streams in fuzzed
  segments (no request left suspended, no spin, pools returned).
- `tests/nginx_peer_test.py` (`http_nginx_peer`, seven fixture tests): owned inherited
  listeners, delayed HTTP readiness, startup diagnostics, bounded non-readiness,
  fragmented responses, terminate/kill/reap, client failure and simultaneous distinct
  ports. The parent tracks every fixture process and cleans up even broken mutants. nginx uses
  five temporary paths under its private prefix so nonroot distro installs cannot
  inherit unwritable `/var/lib/nginx` paths. Readiness consumes a separate connection;
  the pipeline client still owns its connection. Mutations: `tests/mutations.json`.
- `tests/pipeline_interop_test.py` (`http_pipeline_interop`):
  `examples/pipeline_client.cpp` (eight coroutines, one io_uring connection, 60 requests,
  every fifth HEAD) against Python's http.server, nginx when installed, and the vtr
  server; each response checked against its own request.
- Fuzz targets (libFuzzer, `linux-fuzz` preset; corpora replay as tests elsewhere):
  `http_parser_fuzz` (head and decoder), `http_scan_fuzz` (the selected SIMD scans against portable ones; NEON in the
  `linux-aarch64` preset's replay,
  whole against byte-at-a-time parsing), `http_chunked_fuzz` (the decoder alone, the
  output independent of segmentation).
- `tests/interop_test.py` (`http_interop`): `examples/hello.cpp` on io_uring sockets
  against curl (chunked upload, connection reuse, HEAD), Python `http.client` and raw
  pipelining. The M1 web-app tests repeat this over the native stack on TAP and QEMU, and
  check Date per composition. `http_interop_exchange` and `http_pipeline_interop_exchange`
  run the same and the pipelined client's test against `examples/hello_exchange.cpp`: the
  server waiting for its buffers, on `uring::source_tcp_exchange_stream` (decision 0121)
  through `io::stream_as_byte_stream` (`examples/source_exchange_listener.hpp`).
  `http_uring_bench` keeps the ordinary `examples/exchange_listener.hpp`.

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
