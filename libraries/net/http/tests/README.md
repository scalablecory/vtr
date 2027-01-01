# http's tests

What each test covers, the evidence behind the README's Verification.

## Unit and contract tests

- `tests/http_test.cpp`: parser under every segmentation, a rejection table for framing
  ambiguities and malformed heads, chunked decoding, trailers, the date format, and the
  server over simulated streams: pipelining, chunked uploads in 3-byte segments,
  smuggling, slowloris 408, idle close, 100-continue, 413 and 431, trailers, Date only
  with a wall clock, detach and forward against a budget, streamed uploads of 100 KB
  through a 16 KiB buffer (length and chunked with trailers), streamed responses (chunked
  with trailers, declared length, HTTP/1.0, HEAD), unread bodies drained, lazy
  100-continue, one buffer held under a slow handler, zero-copy lease writes, pipelined
  responses held and sent together (not when the next request is incomplete).
- `tests/http_date_test.cpp` (`http_date_test`): the Date field's sources, a head's
  version as an access log names it, `detail::same_authority`, the Host against
  `:authority` comparison http2 and http3 share, in both argument orders, and the standard
  statuses' reason phrases.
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
  `http_frames_awaited` the same for the awaited kind (`tests/frames_awaited.json`).
- `tests/http_awaited_test.cpp` (`http_awaited_test`): the awaited kind: the response sent
  only when the awaitable completes, its throw a 500 before the head, pipelining, no
  response buffer (503), frames from the allocator given; the peer watch: a half-close or
  a reset stops the handler, with or without a body, a pipelined request already in the
  buffer ends the watch without stopping the handler, `detach()` refused while watched.
- `tests/http_mixed_test.cpp` (`http_mixed_test`, 19 cases): the mixed kind: requests
  served by the kind `streams(head)` picks, pipelined in order; a held awaited response
  sent before the close of the streamed request behind it that aborts (with nothing
  buffered, a write buffered, or a status of 600), and whose buffer, the pool's last, is
  then there for the streamed request; a streamed
  status outside 200 to 599 left unfinished answered 500, with and without a held response
  in front and a buffered write, in the connection buffer when the response pool is empty,
  and in place of a failed body's status, and ignored once the head went out; a streamed
  request's `out.stop()` requested at the peer's half-close or reset while it waits, or
  during its body (a partial body, or after a chunked one), and the server's stop; a
  pipelined request after its body ends the watch without a stop; a body sent in pieces
  read whole; a finished streamed request keeping its connection open; a half-close while
  the handler waits for the body stopping it.
- `tests/http_pulled_test.cpp` (`http_pulled_test`): the pulling kind: a body many times
  the connection buffer (length and chunked), body pieces sent apart read whole, a slow
  reader, an unread body drained and the next request served, 413 mid-body and before the
  call, the peer closing mid-body, 408, 100-continue sent only when the handler reads, and
  the peer's drop requesting the handler's stop during an upload and after a body.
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
- `tests/http_failure_test.cpp` (`http_failure_test`): the README's handler-failure table
  over simulated streams, with and without `abort()`, and a streaming handler's
  `failure_response` (before the head and not after; a HEAD; after a failed body; the
  buffer its unsent response held, none free, and a forwarded answer: the bare 500
  stands); the native stack and io_uring in `tests/integration/http_failure_test.cpp`, the
  in-tree runtime on QEMU (five connections failing at once within the four-slot exception
  pool) in `tests/freestanding/http_exceptions.cpp`. Its last cases refuse frames
  (decision 0124): a connection's task (the 503, the next connection served), a request's
  (closed, counted; Clang elides that frame into the connection's, so there it is served),
  and a lingering rejection's (the 503 written by the accept loop).
- `tests/http_refusals_test.cpp` (`http_refusals_test`, 6 cases): what the server refuses
  itself. A `refusal_response` is given the head where there is one, and may choose the
  status; without a body from it, or with a forwarded one, the server's line goes; an answer
  to HEAD has GET's length and no body; one behind a request that was served has nothing of
  that request; a connection without room.
- `tests/http_cut_test.cpp` (`http_cut_test`, 10 cases): 5,000 requests on one connection,
  which nobody ends; a body the client ends early (RFC 9112 section 8). A streaming
  handler stopping at a Content-Length body cut by the client's close, one writing and
  finishing a 200 after it, one throwing after it, a chunked body without its last chunk
  and one never read: each the server's 400 alone. After the head went out the connection
  closes with no last chunk; a reset gets no answer, the handler's writes refused; a body
  ended whole, then closed, is answered as usual; a buffered handler's cut body is
  answered 400 without the handler. The pulling handler's case is `http_pulled_test`'s.
- `tests/http_held_test.cpp` (`http_held_test`, 15 cases): an answer that is ready while
  the next request is there: it goes as soon as that one's handler waits (awaited,
  pulling, mixed, streamed), also when the handler waits for the client's reaction to it;
  it shares a send with those of handlers that never wait; a handler that ends, throws or
  reads its body while it is on its way is answered behind it, as are a HEAD, a last
  request and a bad one; when the client takes nothing or the server stops, the handler is
  stopped and nothing follows, also when it took the connection's buffer; an answer in the
  last response buffer isn't held; each frame refused in its turn, where nobody waits for
  the other; and random pipelines of all kinds, with clients that read late or too late
  and a server that stops at any time. A held answer's send beside the watch's read over
  TLS has no case here: it is one write beside one read, `full_duplex` of the stream
  contract, which `tls-stream` and the TCP streams run.
- `tests/http_stop_test.cpp` (`http_stop_test`, 28 cases): what a stopped server still
  sends, by every kind of handler: a last word with each level, a send that the stop finds
  under way, an answer held for the next one, a body that is not all there (answered,
  finished, asked for twice, thrown over, not begun, partly there; left without a word: a
  503, or a cut answer when a part has gone), an answer whose body is being discarded;
  what a head after the stop says; for how long, with a client that reads slowly or
  nothing, a writer without an end and one that is late, a send without a frame; how long
  the connection stays; and `server_config::cut` during a send, before one, while the
  connection lingers and while it waits for a request.
- `tests/http_ending_test.cpp` (`http_ending_test`, 5 cases): the same end without a
  connection: what the close does for every combination of the last send, a request that
  was waited for, a cut answer, a whole one before it and the stop; and until when sends
  go on.
- `tests/http_abandoned_read_test.cpp` (`http_abandoned_read_test`, 9 cases): a connection
  whose task is destroyed while it reads (quiet, beside a handler, for a body, behind its
  last answer) or sends an answer from its own buffer, over a stream that keeps the lease
  as a system does: the buffer is back in its pool, and the memory with the allocator,
  only when the stream gives the lease back. One that each refused block ends gives up no
  read. And a handler that gives up a read of the body and goes on: one connection ends,
  and what the client still sends is read into another buffer.
- `tests/http_kept_read_test.cpp` (`http_kept_read_test`, 25 cases): the read that waits
  beside a handler and is the next request's, over the same stream: what it saves, when it
  is not kept, what comes or ends while the answer is on its way, that a client which
  leaves then touches no frame that has ended, and random connections.
- `tests/http_kept_read_streams_test.cpp` (`http_kept_read_streams_test`, 6 cases): the
  same over an exchange stream with each block refused, and quiet between its requests,
  and over TLS: the count of reads, and a stop while a large answer is written and the
  read waits for room behind it; TLS whose large buffers go back in each pause, and a
  quiet time that passes while the read waits behind an answer of 44,000 to 62,000 bytes.
- `tests/http_quiet_test.cpp` (`http_quiet_test`, 14 cases): the connection that gives its
  buffer back while nobody asks anything, over the same stream: when it does and when it
  never does, each way in which the wait ends, the next request whole whatever its pieces,
  a stream with memory of its own, which is asked first, and its own end after it said no,
  the small room after the connection's
  destruction, and the slabs of 200 such connections.
- `tests/http_kept_read_linux_test.cpp` (`http_kept_read_linux_test`, 3 cases): the count
  of reads over io_uring's sockets, as byte streams and as exchange streams, and a quiet
  connection over both.
- `tests/http_late_reset_test.cpp` (`http_late_reset_test`, 7 cases): an HTTP/1.0 answer
  cut behind a whole one, for rooms and text: the whole one arrives, over sweeps of its
  size on slow TLS and on native TCP, also at a client that has closed its side; the
  connection's first answer is reset at once; who sends on, stalls or has gone holds the
  connection no longer than `linger`, and `cut` ends the wait; and text whose framing
  shows the cut closes in good order.
- `tests/http_rooms_ends_test.cpp` (`http_rooms_ends_test`, 29 cases): the suite
  `vtr/http/testing/room_ends.hpp` over HTTP/1.1 (`tests/rooms_twin.hpp`), for a streaming
  handler and for a mixed one.
- `tests/http_rooms_short_test.cpp` (`http_rooms_short_test`, 16 cases): rooms when
  something runs short: two buffers for a handler with slices and text, also on native
  TCP, which keeps what it sent until it is acknowledged; a pool that is empty under a
  long answer, before the status is chosen, or while an earlier answer is on its way; each
  frame refused in its turn, over TLS too; the `write_timeout` of an answer that was held;
  a request's body that fails behind a refused handler or a throw; and a status that
  changes between the writes, an answer given up before it began. `tests/rooms_below.hpp`
  has the native stack and TLS below the server and its client.
- `tests/http_rooms_streams_test.cpp` (`http_rooms_streams_test`, 2 cases) and
  `tests/http_rooms_linux_test.cpp` (`http_rooms_linux_test`, 1 case): the suite
  `vtr/http/testing/rooms.hpp` over HTTP/1.1 on simulated, native and io_uring streams
  (`tests/rooms_over.hpp`; `tests/answer_bytes.hpp` reads the answers). On Windows the
  second runs over IOCP's sockets (`iocp_http_rooms_test` in `tests/windows`).
- `tests/http_rooms_test.cpp` (`http_rooms_test`, 17 cases): what rooms put on the wire
  that HTTP/1.1 alone has: one send with its length, one chunk for many slices, long
  slices and short ones, a declared length, HTTP/1.0 (with each frame refused in its turn,
  and with a request's body that doesn't come, as text too), answers behind one another,
  one held in front of another, `Expect`, a request body that is not read, trailers
  without a place, a flush of nothing, two writers over a stream that holds `io::more`,
  and a connection that is destroyed under a send.
- `tests/http_rooms_random_test.cpp` (`http_rooms_random_test`, 4 cases): random pipelined
  requests answered by random writers, with rooms and with text, over a random stream and
  a pool of one to six buffers, with a stop, a client that leaves or takes nothing, a body
  that doesn't come, and a refused frame: every answer whole, or one that the client can
  tell isn't, for a reason that is there and with the status of its handler, and
  `finish()` says which. 1,500 connections each, and with rooms 200 over native TCP and
  200 over TLS, without refused frames there (the short test has them).
- `tests/http_expect_test.cpp` (`http_expect_test`, 2 cases): `100 Continue` goes ahead of
  an answer that is written and not sent, and never behind the answer's head.
- `tests/http_levels_test.cpp` (`http_levels_test`, 5 cases): which writes of a streamed
  response wait for more of it, and how `io::write` and `io::flush` reach the stream; a
  flush with nothing buffered makes an empty send behind each kind of write, none behind a
  flush, and harms nothing behind the response's end; a
  whole answer goes with `io::write`, one that closes the connection too, and so does a
  head longer than its room with no body behind it (GET and HEAD).
- `tests/http_room_test.cpp` (`http_room_test`, 21 cases, one of them in a Debug build
  only): a room, its slices and the list of what was written, without a server: the order,
  what stops the program, who holds a buffer and until when, refused memory, who waits in
  line, and random writers beside a plain string.
- `tests/http_bodies_test.cpp` (`http_bodies_test`, 9 cases): bodies and responses past
  one buffer: a 60 KiB Content-Length body (and a request pipelined after it) and a 60 KiB
  chunked one with its trailer to a buffered handler, a 100 KiB buffered response, its
  HEAD and its `Connection: close` form, twenty added fields, a write the further buffers
  refuse (failed whole), a long head with no buffer (503), a gathered body's memory refused
  (503), `detach()` refused for a gathered body and `take_arena` keeping it.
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

## Mutations

`tests/pipeline_mutations.json` and `tests/mutations.json` (the configs' `valid()`, the
head budget, the arenas' checks, the handler boundary; `tools/mutate.py --spec`). One
boundary mutant survives, by design: the explicit close of a stream without `abort()`,
which the stream's destruction right after repeats.

## Fuzzing

- `http_pipeline_fuzz`: the pipelined receive side over fuzzed response streams in fuzzed
  segments (no request left suspended, no spin, pools returned).
- Fuzz targets (libFuzzer, `linux-fuzz` preset; corpora replay as tests elsewhere):
  `http_parser_fuzz` (head and decoder), `http_scan_fuzz` (the selected SIMD scans against
  portable ones; NEON in the `linux-aarch64` preset's replay, whole against byte-at-a-time
  parsing), `http_chunked_fuzz` (the decoder alone, the output independent of
  segmentation).

## Real peers

- `tests/nginx_peer_test.py` (`http_nginx_peer`, seven fixture tests): owned inherited
  listeners, delayed HTTP readiness, startup diagnostics, bounded non-readiness,
  fragmented responses, terminate/kill/reap, client failure and simultaneous distinct
  ports. The parent tracks every fixture process and cleans up even broken mutants. nginx
  uses five temporary paths under its private prefix so nonroot distro installs cannot
  inherit unwritable `/var/lib/nginx` paths. Readiness consumes a separate connection;
  the pipeline client still owns its connection. Mutations: `tests/mutations.json`.
- `tests/pipeline_interop_test.py` (`http_pipeline_interop`):
  `tests/http_pipeline_client.cpp` (eight coroutines, one io_uring connection, 60
  requests, every fifth HEAD) against Python's http.server, nginx when installed, and the
  vtr server; each response checked against its own request.
- `tests/interop_test.py` (`http_interop`): `tests/http_hello_server.cpp` on io_uring
  sockets against curl (chunked upload, connection reuse, HEAD), Python `http.client` and
  raw pipelining. The M1 web-app tests repeat this over the native stack on TAP and QEMU,
  and check Date per composition. `http_stream_interop` runs it against
  `tests/http_stream_hello_server.cpp`, whose handler streams its text.
  `http_interop_exchange` and `http_pipeline_interop_exchange` run the same and the
  pipelined client's test against `tests/http_hello_exchange_server.cpp`: the server
  unchanged on `uring::tcp_exchange_stream` (decision 0054) through
  `io::stream_as_byte_stream` (`tests/http_exchange_listener.hpp`), which
  `http_uring_bench` uses too.

## The usage guide's examples

`http_first_runs`, `http_report_runs`, `http_fetch_runs` and `http_count_test_runs`
compare each example's output with its `.out` file: the first three over io_uring's
sockets with Python's `http.client` and `http.server` as the peer (`examples/*.py`), the
last over simulated streams on virtual time.
