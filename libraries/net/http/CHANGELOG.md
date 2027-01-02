# Changelog: http

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Fixed: over TLS a client that asked, ended its side and then read slowly lost the end of
  its answer, up to what TLS still held at the close. Every close of a connection now
  waits until the stream has sent all, for `write_timeout` at most, where only the
  server's stop did; `server_config::cut` ends the wait. New hazard: "A client that ends
  its side and doesn't read holds its connection". A stream sees a write of no bytes with
  `io::flush | io::end` in place of `shutdown_write()` at the end of a kept connection.
  Usage guide unchanged: a program sees none of it.
- Changed behaviour: without memory the program ends (decision 0295), in a handler too: a
  `std::bad_alloc` that it throws is no 500. A request that finds a pool without a buffer
  that can't grow gets no 503. `server_stats::no_buffer`, `arena_refusals`,
  `response_refusals` and `frame_refusals` stay 0.
- Changed: `vtr/http/testing/room_ends.hpp` has no cases of refused memory any more; its
  `site`, `sorry_site` and `mixed_site` take the timers alone, and a version names no
  `refusal`.
- Changed behaviour: `client::receive` says `message_too_long` of a head over `max_head`, as
  it does of one over its buffer, and no longer `io_failure`. Interim (1xx) heads give their
  room in the arena back, in both clients, so a server that sends many takes no memory.
- Fixed: a pipelined request of more than sixteen fields, and an abandoned response whose
  head did not fit one pool buffer with its entries, ended the program (decision 0295 made
  the arenas over those rooms panic). The first is answered without its answer before it
  being held; the second is read into an arena that grows to what the limits allow.

- Added: a handler with `quiet_after()` (`http::resting_handler`) has connections that
  give their read buffer back when nobody has asked anything for that time, and wait on
  with 256 bytes. `http::default_quiet` is one second. A stream that holds memory of its
  own (`http::resting_stream`) is asked for it then. A handler without the member costs
  nothing and changes nothing.
- Changed behaviour: the read that waits beside an awaited handler is no longer canceled
  at the handler's end when the connection goes on with nothing left to read. It waits
  while the answer goes out and is the next request's, which saves a cancel and a read for
  each. A wrapper around a stream sees a read that begins under one request and ends with
  the next one's bytes, and one that is under way beside an answer's write.
  Usage guide unchanged: a program sees none of it.
- Fixed: over a stream whose reads nobody may give up (`io::stream_as_byte_stream` of an
  exchange stream panics), a refused frame ended a connection whose handler waited, and
  the program with it. The connection's read ends first now, and then the failure goes on.
  Usage guide unchanged: a program sees none of it.
- Changed: a server's stop that comes while the last answer is being written flushes it
  before the connection's read is canceled. Over TLS, canceling a read that waits for room
  behind an answer can end the output; an answer that is in TLS whole when the stop comes
  can still be cut so, by a client that asks for a new key and ends its side.
  Usage guide unchanged: a program sees none of it.
- Fixed: a connection whose task was destroyed while a read filled its buffer (the watch
  beside a waiting handler, a body's reader, the drain behind a last answer) gave that
  buffer back to its pool at once, and the system could still write into it when another
  connection had it. The buffer goes back when the read has ended. The pools and the
  allocator of the frames have to outlive such reads, not only the connections.
  Usage guide unchanged: its programs let their servers end.
- Fixed: a handler that destroyed a `body.read()` while it waited, and then read again or
  returned, could have two reads write into one place, or the connection's watch resume
  the read that was gone. The next read fails now, and that one connection ends.
  Usage guide unchanged: none of its handlers gives up a read.

- Changed behaviour: a text handler that throws after its head went out no longer resets
  the connection when the answer's framing shows the cut (chunks without a last one, fewer
  bytes than the `Content-Length`): it closes in good order, as rooms do. Over HTTP/1.0
  without a length it is a reset, as before. A client that waited for `connection_reset`
  sees the end of the stream inside a message instead.
  Usage guide unchanged: it speaks of a cut connection, which it still is.
- Fixed: the reset that cuts such an HTTP/1.0 answer threw away the whole answer to the
  pipelined request before it, while that was still on its way. It waits up to `linger`
  now, when a whole answer went before. New hazard: "A reset can take the answer before it
  along, from a client slower than `linger`".
- Added: a stream's optional `no_more_requests()`, called when the connection begins to
  close: what is read after it is no request.
  Usage guide unchanged: only a wrapper around a stream has a use for it.
- Changed behaviour: the server's stop cuts no answer. What a handler writes after its
  stop reaches the client, as over HTTP/2; over io_uring and on Windows it was lost
  before. A send that is under way at the stop goes on for its own `write_timeout`, and
  all that is sent after the stop has one `write_timeout` together.
  New hazard: "The server's end waits for a client that doesn't take its answer", for one
  `write_timeout` (30 s unless set) and `linger`; the stop ended such a send at once.
- Added: `server_config::cut`, a token that ends what a stopped server still sends and
  drains: for a program whose end doesn't wait for that.
- Fixed: the stop in the middle of a request's body gave the handler `connection_reset`
  and threw its answer away, and a finished answer whose request was still being discarded
  was dropped. `body.read()` is `canceled` now, the handler may answer, and the finished
  answer goes, with `Connection: close`. A handler that hears `canceled` and then neither
  writes, sets another status nor calls `finish()` is not answered for: its client gets a
  503, or a cut response when a part has gone (over HTTP/1.0 without a length, a reset).
- Fixed: a connection that ended with its request at the stop didn't linger, so bytes that
  the client still sent could turn the close into a reset and lose the answer. All of an
  answer is handed to TCP before the close too: over TLS the last part was lost when the
  answer's head had promised to keep the connection. A head that goes after the stop says
  `Connection: close`.
- Fixed: the stop ended the reading behind a rejected connection's 503
  (`lingering_rejections`), which could turn into a reset.
- Fixed: over HTTP/1.0 without a length, an answer that a refused coroutine frame ended
  closed in good order, so the client took the part for the whole: a reset now. And one
  that its handler had ended with `finish()` is no longer reset when the rest of the
  request's body doesn't come.
  Usage guide unchanged: no program does anything for it.
- Fixed: a streaming handler that threw before its head went out was not answered with its
  500 when the rest of the request's body then didn't come or couldn't be read: the client
  got a reset.
- Fixed: a response that fails or is given up with `abort()` after its head, over HTTP/1.0
  without a length, ends with a reset: the client took what it had for the whole.
- Fixed: after a send whose frame was refused, what a handler wrote long after the stop
  was lost.
- Changed: how a server's connection ends is one type, `detail::connection_ending`, with a
  test of its own; nothing behaves differently.
  Usage guide unchanged: no program sees it.
- No `100 Continue` is sent once the server stops: the body is not read any more.
- Fixed: `flush()` said true while TCP still kept what an earlier `io::write` gave it, to
  the end of its turn: a handler that then computed for long held it back. With nothing
  buffered it makes an empty send with `io::flush` now, unless the last send was one.
- Added: `vtr/http/testing/room_ends.hpp`, how a response with rooms gets its last bytes
  out, as a suite that each version of HTTP with rooms runs; `http2` is the first.
  Usage guide unchanged: it is for tests of a server.
- Fixed: a finished answer waited for the handler of a pipelined request behind it, for
  good when that handler waited for the client's reaction to the answer. It is sent as
  soon as that handler suspends, and before a streamed request's handler begins (decision
  0293, item 12). Handlers that never wait still share one send. The hazard "A finished
  answer waits for a pipelined request's handler" is gone.
- Fixed: a finished answer that waited for the next pipelined request's could have the
  pool's last response buffer, and that request got 503. Such an answer goes at once. That
  helps over a stream that gives the buffer back when its write completes; native TCP
  keeps it until the client has acknowledged the bytes, and the 503 remains there.
- Fixed: a streaming handler that sent its head and then read the body of a client that
  waits for `100 Continue` sent that line in the middle of its answer. It sends none then;
  the body is read when the client sends it.
- An answer that closes its connection, and the end of a `client`'s request, go with
  `io::write` and not `io::flush`: they leave at the turn's end, on io_uring in one system
  call with what other connections wrote. `flush()` is a flush as before.
- The server gives all pieces of an answer but the last, and held answers in front of the
  one that no longer fits behind them, to the stream with `io::more`: 16 small answers to
  requests in one write are two TLS records, not three (decision 0293).
- Added: `http::room` and `http::slice` (`room.hpp`, decision 0294). A streaming handler
  whose `stream` takes `http::room_stream auto& out` asks its response for a buffer
  (`co_await out.send_room()`), fills parts of it in any order, and writes them in the
  order that the body has. Over HTTP/1.1 and HTTP/2; for HTTP/3 it has a second `stream`
  that takes `http::plain_stream auto& out`, and without one its server does not compile
  and says so. A handler that takes any `auto& out` is served as before, and costs as
  much. Over HTTP/1.1 a small answer is one send with its `Content-Length`. A response
  pool has two buffers for each response with rooms that is under way, or it can be
  answered 503. The usage guide has a bill whose total stands first (`http_bill`).
- Changed: servers over several kinds of stream in one program share the coroutine that
  starts a handler's awaiter: `hello_web` is 816 bytes smaller on KVM.
  Usage guide unchanged: no program sees it.
- Changed behaviour: a server ends no connection for the number of its requests, unless it
  is told to: `server_config::max_requests_per_connection` is `http::no_limit`, and was
  1000. Who counted on that sets it.
  Usage guide unchanged: it never named the limit.
- Added: a streamed response's writes take a level: `write(piece, io::write)` sends what
  is buffered with the piece, and `write(piece, io::flush)` is a write and `flush()`.
  Without one it is `io::more`, as before (decision 0293).
- `response::begin_body()` and `body_turn()`: two that write a whole body in steps into
  one response (`web::page`) can tell whose it is.
  Usage guide unchanged: a handler has no use for it.
- A handler with `refusal_response(head, why, rs) noexcept` (`refusing_handler`) writes the
  body of what the HTTP/1.1 server refuses itself, a connection that finds no room too
  (`busy_reply(pool, handler)`).
- Fixed: a HEAD request that the server refuses itself got the text of the refusal as
  content; it gets the fields alone (RFC 9110 9.3.2), behind empty lines too.
  Usage guide unchanged: it shows no refusal's body, and `web`'s guide has the use of this.
- `request`, `response_fields` and `retained` say that they belong to one core
  (`for_one_core`), so `net::run_on_every_core` refuses to give one to all.
  Usage guide unchanged: a program does not write it.
- Fixed: the peer watch covers a request with a body in the awaited, pulling and mixed
  kinds. The watch reads into the connection buffer's spare room without taking the body
  away and stays with it while it is incomplete; the body reader pauses the watch before
  each read and restarts it after, so one read is outstanding. A request whose body fills
  the buffer with no spare room is not watched while the handler leaves it unread. A
  pipelined request already in the buffer after a buffered awaited request ends the watch
  without stopping its handler. A failed read leaves the buffer and the body borrowed
  from it intact.
  Usage guide unchanged: the guide does not mention the peer watch.
- `reason_phrase` (`parser.hpp`) names every standard HTTP status, the registered
  extensions (507 among them) and the 1xx, 2xx and 3xx codes it left as "Status": 401,
  403, 406, 409, 410, 415, 422 and 429 are among the phrases now written in a status line
  and in a prepared head. `web`'s `src/respond.cpp` mirrors the 4xx and 5xx phrases as
  response bodies.
  Usage guide unchanged: it shows statuses whose phrases did not change.
- `detail::same_authority` (`parser.hpp`, body in `src/authority.cpp`): the Host against
  `:authority` comparison after RFC 3986 6.2 that http2 and http3 each held a copy of,
  now one copy both link (hello_web 2,624 bytes smaller on kvm-x86_64).
  Usage guide unchanged: the declaration is in `detail` and for http2 and http3 only.
- Tests: `http_accept_integration_test` drives the accept loop through EMFILE with a
  connection whose descriptor closes after the connection's end (the loop wakes at the
  listener's `descriptor_freed()`), and over a listener without that token (it wakes at
  the connection's end, `accept_gate::connection_ended`).
- `pipelined_client` has the member type `lives_on_network`, by which `net::run` refuses a
  program that returns one (decision 0261).
  Usage guide unchanged: nobody returns one in it.
- Fixed: the server's templates compile for 32-bit targets, where a declared length was
  narrowed without a cast.
- Fixed: a request body the client ends early (its side closed before a declared length
  or the last chunk, RFC 9112 section 8) is never answered with a success. The server
  answers 400 ("request body incomplete", counted in `bad_requests`) when no response has
  started, whatever the handler wrote, finished or threw after the failure, and closes the
  connection, the response cut short, when one has; a peer that reset gets no answer.
  Every body failure under a streaming handler, or in the drain after it, now gives its
  response up at once: `out`'s writes, flushes and finish return false and send nothing.
  A buffered handler's cut body is answered 400 too (it was closed without an answer).
  Known hazard removed: "A body that the client ends early gets the handler's answer".
  The usage guide's `word_counter` loses its own 400 for a cut body; its test's output
  says the server's ("request body incomplete", and `bad 4`).

- Added: the usage guide, `USAGE.md`, and its examples: `http_first` (a counter of the
  words of an upload of any size, its body read as it comes), `http_report` (a report of
  millions of rows written as the client takes it), `http_fetch` (the client against
  stations that answer, are not there, say nothing or hang up) and `http_count_test` (the
  first handler tested over simulated streams). The README's per-test evidence moved to
  `tests/README.md`. The interop tests' programs moved from `examples/` to `tests/`
  (`tests/http_hello_server.cpp`, `tests/http_hello_exchange_server.cpp`,
  `tests/http_exchange_listener.hpp`, `tests/http_pipeline_client.cpp`), their targets
  unchanged. New hazards:
  - "A body that the client ends early gets the handler's answer";
  - "A slow reader of a streamed response is bounded per buffer only".

- Added: a handler's optional `response_written()`, which `connection` calls after each
  response is written whole, before it reads the next request (an event log ends the
  request when the transport has sent those bytes, decision 0244 A1). A handler without it
  compiles nothing.
  Usage guide unchanged: a host's hook, not a task the guide shows.

- Added: `peer_streaming_handler` and `detail::call_stream` (`peer.hpp`): a streaming
  handler with `stream(head, body, out, peer)` is called so when the connection knows its
  peer, by this server and by http2's and http3's; the three-argument form is unchanged.
- Changed: a sent reply's teardown (`detail::end_reply`) and `response_more`'s checks
  past its inline state are out of line, so the HTTP/1 send loops grow less for the
  response chain (hello_minimal `buffered_request` +668 bytes on kvm-x86_64, was +1000).
- Changed (decision 0124 item 1): a buffered or awaited handler's body longer than the
  connection buffer is gathered into the request's arena up to `limits.max_body` (was
  413); memory refused is 503 (`arena_refusals`). `request::detach` refuses such a body
  (counted in `retention_budget::refused`); `take_arena` keeps it.
- Changed (decision 0124 item 1): `response::write` goes on past the response buffer into
  further `resp_pool` buffers, failing whole when none is left; a buffered response's head
  longer than `header_room` is sent as its own pieces (no buffer: 503, counted in the new
  `server_stats::response_refusals`). Added `vtr/http/response_more.hpp`
  (`response_more`), `response_fields::added()`, `more()` and `reset_fields()`, and the
  `response` constructor's further-buffer pool and memory.
- Changed: added fields and trailers have no count limit: `max_extra` and `max_trailers`
  became `inline_fields` and `inline_trailers`, the inline fast path, with the rest in
  the response's memory. Field and trailer counts (`request_head`, `response_head`) are
  `std::uint32_t` (were 16-bit).
- Changed (decision 0124): `serve()`'s accept loop takes its failure path from
  `io::accept_gate` (`server_stats::accept_gate`): with no descriptor free
  (`no_descriptors`) and connections open it waits for one to end, with no timer; memory
  and descriptors with none open keep the counted `accept_backoff`. Each connection's end
  wakes it (`tests/integration/http_accept_test.cpp`).
- Changed: a refused coroutine frame fails one connection, not the process (decision 0124):
  `serve()` answers a connection whose task's frame is refused with the busy 503 and
  closes it, closes one a later refusal ends, and counts both in
  `server_stats::frame_refusals`; a lingering rejection whose frame is refused gets its
  503 from the accept loop. The connection tasks take the stream by reference and move it
  in before their first suspension; `spawner`'s comment says `spawn` must start the task
  now. Added `spawn_started` and `busy_reply`, which web_host's accept loop shares.

- Changed: a streaming handler's throw before its head is answered by the handler's
  `failure_response` too (decision 0105 item 1), written into a response buffer and sent
  with a Content-Length; the bare 500 stays when no response buffer is free or the answer
  forwards a body. A throw after the head still resets the stream.
- Removed: the server that waited for its buffers (decision 0122, superseded by 0124):
  `vtr/http/sources.hpp` (`http_sources`, `http_storage_source`, `source_state`),
  `vtr/http/source_stream.hpp` (`serve_sources`, `serve_connection_sources`,
  `source_listener`, `source_stream`), `detail/server_sources.hpp`, their tests
  (`http_sources_test`, `http_sources_transport_test`, `http_sources_refused_*`,
  `http_frames_sources`) and the freestanding probe. An empty pool is refused at once
  with a 503, as it always was without sources; the four hazards the waits brought go
  with them. examples/hello_exchange.cpp is the plain server on
  `uring::tcp_exchange_stream` again (examples/exchange_listener.hpp).
- Changed: `server_config` and `server_stats` are in `vtr/http/server_config.hpp`, which
  `server.hpp` includes.
- Changed: `request`, `response`, `body_stream`, `retained`, `retention_budget` and the
  handler concepts are in `vtr/http/handler.hpp`, which `server.hpp` includes; nothing
  else about them changed.
- Fixed: a pipelined response held for the next request (decision 0052) was dropped when
  that request ended with nothing of its own sent: a mixed handler's streamed response
  that called `abort()`, or found no response buffer, before its head; a head the arena's
  memory refused while the response pool was empty (its 503 had no buffer). The client
  got no reply at all. The held response now goes out before the close, and that 503
  goes out behind it in the connection buffer.
- Fixed: a streaming handler that set a status outside 200 to 599 and returned without
  `finish()` or a flush got no response: the status was found only in the server's own
  `finish()`, after the place of the 500, and the connection closed with nothing sent. The
  server now answers 500 (counted in `invalid_status`), behind a held pipelined response.
  Any 500 or body error a streamed request ends with goes in the closing connection's
  buffer when the response pool is empty. Such a status now takes precedence over the
  error status of a request body that failed before the response started. `abort()` still
  sends nothing.
- Fixed: detach documentation distinguishes the retained body buffer from request-head
  storage in the request arena; retaining the body does not retain that arena.

- Fixed: optional nginx pipeline peer owns its HTTP temporary paths and inherited
  ephemeral listener, waits for a bounded HTTP response, captures startup diagnostics
  and reaps its single process on every exit. Concurrent variants use distinct ports.

- Added: examples/hello_exchange.cpp (`http_hello_exchange`), the server unchanged on
  `uring::tcp_exchange_stream` (decision 0054) through `io::stream_as_byte_stream`
  (examples/exchange_listener.hpp), with the interop tests run against it
  (`http_interop_exchange`, `http_pipeline_interop_exchange`), and `http_uring_bench`, the
  server end to end over io_uring loopback on either stream.
- Added: `request_parser` (`vtr/http/request_parser.hpp`), the request head as a `parse`
  kernel in one pass, over one buffer, a growing buffer or a list of buffers cut anywhere;
  a token cut by a seam is copied into the request's arena. It gives `head_parser`'s result
  and refusals for every input and every cut (`http_request_parser_test`,
  `http_request_parser_fuzz`). The server still uses `head_parser`. The field rules both
  parsers apply moved to `detail/field_rules.hpp`, unchanged. `http` now depends on `parse`.

- Added: the mixed handler kind (`mixed_handler`, decision 0117 item 1): an awaited
  handler with `stream()` and `streams(head)` is served by the streaming path for the
  requests it claims, by the awaited (or pulling) path otherwise; its streamed request
  without a body is watched for the peer's drop. `response_stream::stop()`. A handler
  without `streams` compiles as before.

- Fixed: `on_failure` and `failure_response` got the real head, whose bytes the unwinding
  had freed, when a handler took the request's arena and then allocated from it again:
  the connection now records the take (`request::take_arena` sets a flag the server
  passes, the new last argument of `request`'s constructor; the streaming
  `body_reader::take_arena` when it takes effect) instead of reading what the arena
  holds.
- Fixed: `serve()` given no `arena_memory` kept one in its own frame, which went when the
  listener closed while the connections it had spawned still drew from it (a
  use-after-free); each connection now has one of its own. A connection with an awaited
  handler holds a request one pointer larger: `respond_awaited`'s Clang frame budget in
  `tests/frames_awaited.json` is 1152 bytes (measured 1032).
- Breaking: the parser and both clients take `alloc::arena&` (decision 0114 item 9.5) in
  place of `alloc::arena_ref`: `head_parser::feed` and `parse`, `response_parser`'s
  feeds, `parse_trailers`, `parse_response_trailers` (and `_unfolding`), `copy_into`,
  `copy_fields`, `client::receive`, and the pipelined `receive` and `wait_continue`. An
  allocation is the arena's inline bump, with no erased call. A drained pipelined
  response's head and the server's look ahead at a pipelined request use an
  `alloc::arena` over a room (a pool buffer's, 16 entries on the stack).
  `testing::entries` holds an `alloc::arena` over its storage, released at each
  conversion to `alloc::arena&`.
- Breaking: a request's arena is an `alloc::arena` (decision 0114). `connection`,
  `serve` and `serve_connection` take an `alloc::arena_memory&` after the frame
  allocator in place of an `Arenas` source (without one, `serve` and `serve_connection`
  make one over heap pages); `default_arenas`, `held_arenas` and `limits::handler_room`
  are gone, as the arena takes pages on demand. `request::arena()` returns
  `alloc::arena&`; `take_arena(into)` and `with_arena` take `alloc::arena&`, the take
  moving the arena's pages. `return_arena` is removed: web's frame arena, its one
  caller, no longer gives an arena back. A refusal of the arena's memory is
  answered 503 (`server_stats::arena_refusals`, replacing `no_arena`); a head over
  `max_head` stays 431.
- Fixed: a buffered or awaited handler that took the request's arena and freed it left
  the connection reading the head's method from freed memory (a HEAD could get a body),
  and on_failure and failure_response reading the freed head. The method and keep-alive
  are read before the handler; after a take, on_failure and failure_response get an empty
  head.
- The head parser counts a section's lines for its entry run with a SIMD scan
  (`detail::count_lf`, SSE2 and NEON, portable otherwise) instead of a byte loop, and
  keeps the SSE2 field-value scan out of line: a 4 KiB head parses in 24,201 instructions
  where it took 44,087, a browser head in 5,739 where it took 7,628.
- `peer.hpp`: a handler callable as `h(rq, rs, peer)` (`peer_handler`) is called so, with
  the connection's remote address (an IPv4 peer as its IPv4-mapped address), when the
  connection's stream has `peer_endpoint()` (`peer_stream`); every other handler, and
  every call over a stream without it, is `h(rq, rs)` as before, at no cost.
- A response head writes Content-Type right after the status line, then Server (it was
  Server, Date and the always fields first), so a head prepared with its status and
  Content-Type is the same bytes. Heads as types: `head_type`, `prepared_head<H>`,
  `head_list` and `heads_of_t` (a handler's `prepared_heads`), `default_content_type()`.

- A pulling handler (`pulling_handler`: an awaited handler with `static constexpr bool
  pulls_body = true`) is called after the request head and reads the body through
  `request::streamed_body()` (`body_stream`, a type-erased reader); what it leaves unread
  is drained, and a body that fails is answered by its status (408, 400, 413) instead of
  the handler's response. http2's server takes the same handler.
- `request_head::version_major` (1; http2's server sets 2) and `version_text()`
  ("HTTP/1.0", "HTTP/1.1", "HTTP/2", "HTTP/3"), so an access log names the version that
  carried the request.
- The parser reads Content-Length and the Host field's port with
  `charconv::to_integer` (still at most 19 digits), and both clients write a request's
  Content-Length with `charconv::format_integer`: `http` depends on `charconv`. The
  server's head (status and Content-Length) and `response::write_number` write with it
  too; the fixed-width fields (the Date's two-digit parts, a prepared set's status, the
  parser's version and status digits) keep their in-place code.
- A handler's `always_fields()` (`fielded_handler`, decision 0108 item 17): a prepared
  field set put on every response head, error answers included, for the host's fields
  (Alt-Svc); `handler_fields_ok` refuses a set holding a status line, Server or
  Content-Type, and http2's server takes the same member. A compile-time choice: a
  handler without it adds no code.
- A handler's `unix_time()` may return `std::optional<std::int64_t>`: no Date while it is
  empty (`dated_handler`, `date_field` in parser.hpp; decision 0108 item 10).

- A buffered or awaited handler may answer its own failures (decision 0105): its
  `failure_response(head, thrown, rs) noexcept`, called inside the boundary's catch after
  `on_failure` with the response emptied to a 500, writes the response in place of the
  bare 500 (web's error handlers).

- The awaited kind watches the peer (decision 0102 item 8): while a request without a
  body waits on its awaitable, the connection reads its buffer (`watch_peer`), and the
  peer's end of stream or a failed read requests `request::stop()`; `detach()` is refused
  meanwhile. The awaitable is held as a named object, never elided into the connection's
  frame. `request::with_arena` and `return_arena`, for a router that keeps the arena for a
  handler frame in it (decision 0102 item 7).
- The awaited handler kind (decision 0102): a buffered handler whose call returns an
  awaitable is awaited from one site (`respond_awaited`) before anything is sent; the
  response stays in the response buffer until then, and what the await throws is a 500
  before the head. `request::stop()` gives the connection's stop. `reason_phrase` knows
  502 and 504. Tests: `http_awaited_test`; frames: `tests/frames_awaited.json`
  (`http_frames_awaited`).
- Decision 0100: `limits::handler_room` (1024 bytes) is added to `default_arenas`' size
  for the handler; a streaming handler takes the request's arena with
  `body_reader::take_arena(out)`, effective when the body ends, its trailers in the
  taken arena (nothing taken when the body fails or the handler leaves first). The
  tests' arena sources are `vtr/allocators/testing/arenas.hpp`'s.
- The handler boundary (decision 0096 items 19 and 21): a handler's exception is caught
  where the server calls or awaits it, counted in `server_stats::handler_failures`, and
  given to the handler's optional `on_failure(const request_head&, const std::exception*)
  noexcept`; before the response head it becomes a 500 with an empty body, after it the
  stream is aborted (`io::abortable_stream`) or closed. The request's arena goes back
  after the catch. Tests: `http_failure_test`, an arena-order case in
  `http_entries_test`.

- Every request and response has an arena its caller supplies (`alloc::arena_ref`; the
  parsers take one in place of `alloc::span_arena&`). The server takes each request's
  from an `alloc::arena_source` given to `serve`, `serve_connection` or `connection`
  (a new last template argument and argument; `default_arenas`, sized from the limits,
  when none is given), copies the head and trailers into it, and gives it back when the
  request ends; `request::arena()`, `request::take_arena()` and `body_reader::arena()`
  give the handler the arena; no arena to lend is a 503 (`server_stats::no_arena`).
  `client::receive(arena)`, the pipelined `receive(arena)` and `wait_continue(arena)`
  copy the response head and trailers into the caller's arena. An arena too full is the
  same 431 (or failed receive) as a head over its budget. `detail/head_entries.hpp`, its
  head and trailer reserves and the 12 KiB limit on a buffered chunked body are gone:
  reads fill the buffer. `copy_into` and `copy_fields` (`parser.hpp`) copy bytes and
  fields into an arena. `testing::entries<>` is an arena of `max_head + max_trailer + 64`
  bytes by default.
- Field entries come from a span arena, not a 64-entry table in each head: the parsers
  (`head_parser::feed`, `response_parser::feed`, `feed_unfolding` and the trailer
  parsers) take an `alloc::span_arena&`, and `request_head` and `response_head` hold
  pointers to their fields and trailers. The server and both clients place the entries
  in the read buffer behind each head (`detail/head_entries.hpp`), keeping a head reserve
  free in every read. `limits::max_fields` and `max_fields_storage` are removed: the
  budget is `max_head` (`max_trailer` for trailers), the bytes plus `field_entry_bytes`
  per field, 431 when it is passed. A buffered chunked body may now fill the connection
  buffer less the trailer reserve. `head_parser` and `response_parser` gain `locate()`
  and `parse()`, `feed()` in two steps. `testing/entries.hpp` holds entries for parses
  outside a connection.
- The connection's coroutine frames hold no byte buffer or field table: with Clang, a
  buffered request's largest frame went from 16552 to 3552 bytes, a streamed one's from
  11088 to 5856; with GCC from 2560 to 528 and 1104. Each coroutine has one `send_error`
  call site, the response is built in plain functions (`respond`, `error_response`), and
  the chunked decode step is a plain function.
- `pipelined_client::read_head` moved to `detail/pipeline_read.hpp`. The server's test
  fixture moved to `tests/http_fixture.hpp`; field entry tests in `http_entries_test`.
- A `valid()` on `server_config`, `client_config` and `pipeline_config`, refused where
  it is used: `serve()` returns at once, a connection closes its stream at once (the new
  `server_stats::invalid_config`), `client::begin` returns false and
  `pipelined_client::begin` fails with `invalid_argument`. Among what it refuses: an
  accept backoff of 0 (a spin on a failing accept) and a server name with CR, LF or NUL
  (a field injected into every response).
- Tests renamed `tests/http_client_test.cpp`, `http_pipeline_test.cpp`,
  `http_prepared_test.cpp` and `http_prepared_refused.cpp` (the ctest names are
  unchanged); README to the `Names:` line and the fixed headings ("Ownership,
  cancellation, allocation", "Limits and frames", Benchmarks last).
- `client::read` and `pipelined_client::next_piece` moved to `detail/client_read.hpp` and
  `detail/pipeline_read.hpp` (included by their headers), so neither header holds more
  bodies than before the configs' `valid()`.
- Decision 0093 (arming a timer cannot fail): `server_stats::timer_failures`,
  `client_stats::timer_failures` and `pipeline_stats::timer_failures` are removed, with
  the paths that failed a read or send whose deadline could not be armed.
- `pipeline.hpp`: `http::pipelined_client`, HTTP/1.1 pipelining for coroutines sharing a
  connection (decision 0052): batched sends with handoffs, two send buffers, the flush
  reservation, in-order receives with abandoned responses drained, no pipelining after a
  non-idempotent request until its status, no retries (`retry_safe()`), `Expect:
  100-continue` (`wait_continue`), early final responses stopping the upload, optional
  `request_timing` (`Clock`). Tests (`http_pipeline_test`), fuzz target
  (`http_pipeline_fuzz`), interop with Python's http.server (`http_pipeline_interop`,
  example `http_pipeline_client`), benchmark (`http_pipeline_bench`, not yet measured).
  New known hazards (README):
  - Pipelined receives wait in order, without their own deadline.
  - Request handles must not outlive their `pipelined_client`.
  - A pipelined `finish()` may send.
- The server holds a buffered response whose next request is already complete in the
  connection buffer and sends it with the next (`server_stats::batched`): a run of
  pipelined requests gets one send. The connection gains one lease member (`held_`).
- `client`: a borrowed body larger than the buffer leaves with what is buffered (the head
  too, when not yet sent) and its chunk framing as one gather write; request heads are
  formatted by `detail/request_head.hpp`, shared with the pipelined client.

- `parse_response_trailers_unfolding`: trailers parsed in a buffer the caller owns with
  each obs-fold replaced by SP (RFC 9112 5.2); the client uses it on its trailer buffer,
  so a folded trailer field is unfolded instead of refused (review P9A-6).
  `http_response_fuzz` covers it and checks no CR or LF is left in a value.

- `response_parser::feed_unfolding`: the same parse in a buffer the caller owns, with each
  obs-fold replaced in place by SP before the value is interpreted (RFC 9112 5.2); the
  client uses it, so a folded response field is unfolded instead of refused.
- A chunked `write_borrowed` takes one response buffer (its gather table), never a second
  while holding the first (M3 review M3N-11).
- A chunked `write_borrowed` sends the size line, the borrowed bytes and the CRLF as one
  gather write (one send on a stream with `write_gather`, three on one without).
- Head parsing 4 to 19% faster (README, profiled against picohttpparser and llhttp): the
  Host check is a table, and field values are scanned with one masked load for their last
  part block instead of byte by byte (`detail::invalid_value_char(s, readable_end)`).
- NEON versions of the head scans, selected on AArch64 (`VTR_HTTP_NO_SIMD` still forces
  portable); `http_scan_fuzz` compares whichever SIMD version the target selects.
- The server refuses to send a status outside 100 to 599: a buffered or streamed handler
  that sets one gets a 500 and the connection closes (`server_stats::invalid_status`).
  The response parser reads a status above 599 as 500 (RFC 9110 15: a client treats it
  as 5xx).
- A streamed HEAD response may declare GET's Content-Length without sending it; the
  connection is kept instead of closed for an unmet length.
- The head is formatted once per response (`head_size` removed; the client counts its
  head once). `response_fields::clear_fields`.
- Each pair of 500 paths awaits `send_error` at one site: Clang elides a callee's frame
  into the caller's per call site, and a second site pushed the connection's frame past
  the M1 image's 16 KiB class.
- `server.hpp`'s `connection` is split for navigation (C-O4): the request head and the
  buffered and streamed requests in `detail/server_head.hpp`, the streaming request body
  in `detail/server_body.hpp`, the response, its sends and the graceful close in
  `detail/server_response.hpp`, defined out of the class and included by `server.hpp`.
  No behaviour changed.
- A handler's final status must be 200 to 599: a 1xx, sent as the only response, was
  read by clients as interim, so they took the next response on the connection as this
  one's (M3 review M3N-2). 1xx and 101 are answered with 500 like other invalid
  statuses.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): slow senders are bounded by time, not per peer; borrowed response fields; accept backoff with a full timer heap; the over-capacity 503 can arrive as a reset, beyond `lingering_rejections`; trailers on an unflushed stream are dropped.

- `http::client` (`vtr/http/client.hpp`): requests with buffered heads, copied, owned or borrowed bodies, prepared requests (`prepared_request`); responses parsed by the new `response_parser` (`parse_response_trailers`), bodies read in pieces by length, chunked with trailers, or until close; deadlines on every read and send. Fuzz target `http_response_fuzz`.
- Fewer sends per response: a forwarded body goes with its head in one send when they fit together; a streamed response's first owned buffer carries the head in its headroom; the last send of a response that closes the connection carries `flush_and_shutdown_write`. `response_stream::write_borrowed(span)` sends from the handler's memory.
- Prepared header sets (decision 0028, `vtr/http/prepared.hpp`): `prepare`, `prepare_response<status>` and `prepare_request_fields` at compile time, `prepare_into` and `prepare_response_into` at run time; `response_fields::use(prepared_view)`. `reason_phrase` is `constexpr` (moved into the header). Head lines are now built with trailing CR LF; the bytes are unchanged.
- Phase 7 review fixes (2026-12-09):
  - Response `add_field` and `add_trailer` refuse Content-Length, Transfer-Encoding, Connection and Date (the connection writes them); a second framing field was response splitting.
  - A streamed response refuses body bytes beyond its declared length before sending any, and so does the client's request (the excess was read as the next message: smuggling).
  - `response_stream::abort()`: a response given up midway is seen cut short, not completed.
  - The client's chunked `finish()` no longer fails when the last buffer has no room for the last chunk.
  - A request head over `client_config::max_request_head` (1024; was a fixed 512 found only at sending) is refused by `begin()` or `add_field()`.
  - `client_config::head_timeout` and `body_timeout` bound the whole response head and body.
  - `response_parser` read one byte past a status line ending right after the code; such a line is now accepted.
- `server_config::lingering_rejections` (default 0): that many connections over `max_connections` close gracefully at once in tasks of their own, the 503 then the request drained, so a request already received does not turn the close into a reset. Stat `rejecting` counts them.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- A response send ends at the server's stop as well as at `write_timeout`: a peer that does not read held shutdown for up to 30 s.

- Reads take one deadline per phase (idle wait, head, body, lingering close), armed at the first read that needs it, not one per read: a request in 30 pieces arms 6 timers where it armed 33. Chunked data is moved with `memmove`, not a byte at a time (64 KiB decode 6340 to 5750 ns). The response head stays built on the stack and copied: writing it in place took a counting pass that measured no faster.

- A lingering close drains input into the connection's own buffer. It took a second connection buffer while it still held the first, so under connection churn lingering connections emptied the pool and new connections were closed unread, a reset at the client (seen as one wrk read error in a performance run). A connection that finds the pool empty now gets 503, closes gracefully and is counted in stat `no_buffer`.

- A connection over `max_connections` gets `503 Service Unavailable` with `Retry-After: 1` before it is closed (it was closed without a response); `server_config::reject_timeout` bounds that write.
- A response head over 512 bytes is answered with 500 and counted in stat `oversized_heads` (the connection was dropped without a word).
- No `Content-Type` with 1xx, 204 and 304 responses.

- `server_config::frames`: the server's coroutine frames (each connection and request, and the connection's outermost frame in `serve()`) come from this resource instead of the general allocator.
- Fix: `serve()` retried every failed accept at once, so a closed listener or exhausted descriptors spun the core. It now stops on a closed listener and backs off `server_config::accept_backoff` (100 ms) after a resource failure; stat `accept_errors`.
- Fix: a read or send whose deadline could not be armed (timer heap full) went ahead without it, so a slow sender or a peer that never reads could hold the connection for ever. It now fails, closing the connection; stat `timer_failures`.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Streaming request and response bodies, retention budgets, trailers, Date header, SIMD head parser.
- Responses sent as owned leases (`io::send_owned`).
- A 503 can be sent when the response pool is empty.
- RFC 9110/9112 compliance matrices; fuzz campaign corpus.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
