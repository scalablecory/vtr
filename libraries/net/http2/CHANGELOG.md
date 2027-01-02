# Changelog: http2

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed: the tree that finds a stream by its ID is `core`'s `id_tree`.
  Usage guide unchanged: no caller sees it.
- Changed: a connection has as many streams as its client opens, unless
  `config::max_concurrent_streams` says otherwise (a number without a bound of its own; by
  default `no_limit`, and no such setting is sent). Each open stream takes its records
  from `alloc::default_pool`, or the memory given, and gives them back at its end: an idle
  connection holds none. `connection_storage`, `storage_view` and the `Storage` arguments
  of `server_connection`, `serve`, `serve_connection` and `client` are gone;
  `connection(config, stats, memory)` and `client(stream, timers, pool, config, stats)`
  take their place, and `config::max_field_block` and `config::encoder_table_size` two of
  its arguments. Fields of a list are bounded by `max_header_list_size` alone, which
  counts 32 octets for each. Who reads an event's fields calls `release_fields()` after
  them. A client opens a hundred streams at most before the server's SETTINGS have come.
  A peer that has us go over all of more than a hundred open streams again and again (a
  new initial window, GOAWAYs) is ended with ENHANCE_YOUR_CALM: `stats::walk_floods`.
  New hazard: "Without a limit on streams one client decides how much memory its requests
  take".

- Fixed: over TLS a client that asked, ended its side and then read slowly lost the end of
  the answers that were finished. A connection closes only once the stream has sent all,
  within `write_timeout`; `server_config::cut` ends the wait. Named as a hazard, and as it
  was: "A client that ends its side gives up the answers that aren't finished".
  Usage guide unchanged: a program sees none of it.
- Changed behaviour: without memory the program ends (decision 0295), in a handler too: a
  `std::bad_alloc` that it throws is no 500. A request that finds a pool without a buffer
  that can't grow gets no 503 and no REFUSED_STREAM. `server_stats::no_buffer`,
  `no_response_buffer`, `arena_refusals`, `no_frame` and `frame_refusals`, and the
  connection's `table_refusals`, stay 0.
- `http2::gives_rounds` is async-io's `io::gives_rounds`, which HTTP/3's server asks for
  too.
  Usage guide unchanged: it means what it did, and no handler names it.
- Fixed: after a send that failed or ran out of time in the middle of a frame, the
  connection's GOAWAY and other control frames still went, which the client read as the
  rest of that frame. Nothing follows such a send now.
  Usage guide unchanged: nothing that a handler calls changed.
- Fixed: bytes that a streaming handler wrote while `status` had no body (204, 304) were
  lost when it then set one with a body before the head went: an answer that looked whole
  without them, or a reset. They are kept until the head, which settles the status; one
  set after that changes nothing, where it refused the writes behind it before.
  Usage guide unchanged: none of its handlers changes its mind about the status.
- Added: `server_config::cut` ends what a stopped server still sends and waits for, at
  once, as HTTP/1.1's does. Without it a client that takes nothing held a program's end for
  the whole `write_timeout` or `window_timeout`. `run`'s second token, which tells the
  handlers, is called `stop` now; it means what it did.
  Usage guide unchanged: its server ends with its client.
- Fixed: `flush()` and a write of text with `io::flush` said true while TCP could still
  keep the bytes until the end of its turn, so a handler that then computed for long held
  them back. They say true now when all that the client's windows let go has been given to
  the wire with `io::flush`. When nothing is left to send but the stream may keep what it
  got before, that is an empty write. A connection with a streaming handler has 8 bytes
  more, and a streamed answer that flushes nothing costs 21 instructions more.
- Fixed: a handler whose `body.read()` the server's stop ended, and which then returned,
  sent what it had written until then as a whole answer: a part of an echo, or an empty
  200, so its client took the upload for arrived. It is answered with 503 now, or reset
  when its head has gone. What it writes after the failed read stands, and so does its
  `finish()`. A read that failed for another reason is treated alike, but that a
  `finish()` without a word is answered with the failure's own status (408, 413).
  Usage guide unchanged: none of its handlers reads a body piece by piece.
- Changed: what a streaming handler writes with `io::more`, the default, goes when the
  handler waits for something. Before, it stayed until a buffer was full, a flush or the
  end, so an event stream without flushes stood still. Such a handler's head goes with the
  first bytes: without `content-length` unless it declared one, and a throw after that
  resets the stream instead of giving `failure_response`'s answer. A handler that returns
  without a wait is answered as before. `window_timeout` counts for these bytes too.
- Changed: a write returns false once the head of a response without a body (HEAD, 204,
  304) has gone, and after `finish()`.
- Fixed: a graceful stop cut an answer whose handler had returned while its last piece
  waited behind another.
- Changed: a streaming handler that returns at the server's stop has its response ended as
  a whole one. Before, the client saw a reset, for an event stream too.
- Changed: no write, flush or `send_room()` of a streaming handler fails because of the
  server's stop. What is left of the streamed responses `write_timeout` after it is reset,
  counted in `server_stats::stop_timeouts`. Before, the first write that had to wait after
  the stop reset its response, also for a handler that said a last word. A handler that
  writes without an end and does not listen to its stop ends later than before.
- Changed: from the stop on a response waits for window at most for `write_timeout`, when
  `window_timeout` is zero. Before, a client that opened no window could hold an ending
  server for ever.
- Changed: GOAWAY goes at once at the stop. Before, it waited for the output to be empty,
  which a handler that always writes never let happen.
- Fixed: one of several tasks that write a response's text failed when it stood in line
  for longer than `write_timeout`, though the client read. Its time starts anew with each
  piece that goes.
- Fixed: a stream that waits for its next event kept the response buffer of the last one,
  and a stream that was reset could keep one until its connection closed.
- Fixed: the page of `refusal_response` for a streamed request had no end, so its client
  waited for ever.
- Added: the concept `http2::gives_rounds` (`rounds.hpp`), for a program that puts a
  server together to say that its timer service can let ready handlers share packets.
- The connection tells its stream which writes more will follow (`io::more`), and that
  nothing does (`io::write`), so TLS and TCP can fill their records and segments
  (decision 0293, step 4). A streamed answer costs 159 to 321 instructions more, and eight
  at once 1,573 to 2,790, at most 1.6 %. A connection has 40 bytes more with a streaming
  handler, and 8 without.
- Streaming handlers that are ready again at once share packets: the connection lets the
  ready tasks run again, up to 16 times, before it sends what they wrote with `io::more`.
  Eight of them that write 50 bytes each time take 8 segments and not 21.
- The documented size of a connection's state is 109,192 bytes now. The 108,392 and
  108,456 given before left out the 752 bytes of its `connection`.
- A connection and its server find a stream by its ID, and a free place for one, without a
  look at each open stream. Beside 99 streams that wait, a request and its small answer
  cost `connection` 3,171 instructions and not 6,842; alone 3,145 and not 3,164. A
  served connection has 240 bytes more, 109,432. It uses 65,534 places at most.
  Usage guide unchanged: no call is another.
- `connection::next_stream()` looks at the first of the streams that can send, not at
  every stream each time, and names the same one as before. With 64 requests at once a
  small answer costs 920 instructions less. Alone it costs the connection 29 more, though
  a served answer as a whole costs 85 less. A connection has 64 bytes more.
- Added: rooms (`vtr/http/room.hpp`, decision 0294): `co_await out.send_room()` and
  `out.write(slice, level)` for a handler whose `stream` takes
  `http::room_stream auto& out`. At most four buffers of a response are on their way to a
  slow client; a fifth is waited for.
- Fixed: a HEAD whose streaming handler writes the page had `content-length: 0`. It has the
  length of what was written, as its GET.
- Fixed: a streamed handler that was refused a buffer and then threw had two answers, the
  503 and `failure_response`'s, the second cut by the first. It has `failure_response`'s.
- Added: a streamed response's writes take a level: with `io::write` or `io::flush` a
  write is followed by what `flush()` does. Without one it is `io::more`, as before
  (decision 0293).
- A connection looks only at the places up to the last one that a stream is in, not at all
  100 for each frame and each turn. For that `connection` and `server_connection` have 8
  bytes more each: 16 for a served connection.
  hello_web has 1,408 bytes of code less on x86-64 and 2,048 less on AArch64.
- Usage guide: its size of a connection's state, 108,392 bytes, is measured again.
- Fix: a connection that got no memory for a later frame ended while its handlers still
  ran on what it held. They are stopped and awaited now, and the client's connection
  closes at once. A streamed response whose end got no frame ended the program; it is a
  503, or its stream is reset.
- `server_config::head_timeout` (none by default): the time for the client's preface, a
  field block to its last CONTINUATION, and each frame but DATA. New hazard: "No deadline
  for a head unless one is configured".
- The handlers of streams that a client has reset count to the limit on its streams until
  they have ended. A client that resets streams and opens others at once waits for that,
  100 ms at most, before it is refused: `connection::hold_new_streams` leaves the new ones
  unread. New hazard: "Handlers that do not listen to their stop hold up their client".
- Fix: a HEAD whose head got no memory was answered 503 with content.
- For these four changes and the refusal bodies below, hello_web's functions have 3,201
  bytes more on x86-64 and 3,149 on AArch64. It is the price of not ending the program
  when memory is short, of a deadline for a head, and of new streams that wait for a
  handler's end. On x86-64 the largest parts are that wait (`wait_room` and
  `hold_for_room`, +903), `may_begin` (+810), the head's deadline in `read_more` (+527),
  `connection::request_headers` (+281) and a stream's place (`new_ctx`, +249).
- Usage guide: its server sets `head_timeout`.
- A handler with `refusal_response` (`http::refusing_handler`) writes the body of the
  server's own refusals over HTTP/2 too: 408, 413, 431, 500 and 503. For that and the
  announced limit below hello_web has 256 bytes more on x86-64: a head that is refused for
  its length is read as far as its method, for whose sake HEAD gets no body.
- Usage guide unchanged: a router over `web/refusals.hpp` does it for a program.
- `config::max_concurrent_streams` limits the streams of a connection below the places of
  its storage, and is announced; `connection::stream_limit()` says what is.
- Usage guide unchanged: its servers take as many requests as there are places.
- A handler with a member type `for_one` has an object of that type for each request, made
  in the stream's slot and gone with it (`http2::handler_for_each`). A handler without one
  is served as before.
- Usage guide unchanged: its handlers keep nothing for a single request.
- `server_connection::run(ending, cut)`: at `ending` GOAWAY, no new stream, and the
  streaming handlers stopped; the awaited ones go on until `cut`. `run(stop)` does what it
  did.
- Usage guide unchanged: its servers end with one signal, through `serve`.
- HPACK's `find_static` compares the names of the right length, not all 61. What it finds
  is the same.
- Usage guide unchanged: no call and no octet differs.
- Fix: the HPACK decoder copied the name of a growing table's entry from a null pointer
  when the table held no octets, only entries without name and value. No octet was read,
  but the call is undefined, and UBSan ends the program there. `http2_hpack_fuzz` has
  growing tables now, and outputs with room for few octets.
- Usage guide unchanged: what is decoded is the same.
- `window_wait`: a handler with `window_waiting(stream, wait)` and `window_waited(stream)`
  is told once each time a response starts to wait for flow-control window under
  `window_timeout`, with the closed window, its credit, the bytes held and the deadline,
  and once when a DATA frame of it goes again (decision 0244 amendment A4). A handler
  without them compiles to the same code.
- Usage guide unchanged: the guide's handlers set no `window_timeout`.
- Host is compared with `:authority` by http's `detail::same_authority`, one copy that
  http3 links too, in place of this library's own (no change on the wire).
- `detail/server_impl.hpp`, at the file-size limit, split along its seams: the stream
  events and the handler's call moved to `detail/server_dispatch.hpp`, `serve` and its
  admission to `detail/server_serve.hpp`; the connection loop stays. Nothing changes in
  what the server does.
- Usage guide unchanged: the split moves code between detail headers, and Host's
  comparison sends and accepts what it did.
- With `VTR_ASYNC_FRAMES` (coro's full tier, decision 0107 item 4) the server's own
  coroutines enter the running frame when they start and leave it when they end.
- Usage guide unchanged: nothing a server does or sends changes.
- Tests: a client out of stream IDs opens no more streams (RFC 9113 5.1.1), its IDs
  started at 2^31-3 through `connection_test_access`, a friend of `connection` that only
  the tests define.
- Fixed: a request's Host is compared with its `:authority` after RFC 3986 6.2's
  normalization (RFC 9113 8.3.1): `Host: A.Example:443` and `:authority: a.example`
  over https name one entity and are served; byte for byte they were refused. An http or
  https `:path` that is neither path-absolute nor "*" is now malformed, as in `http3`.
- Fixed: the bounds on owed answers (4 PING and 4 SETTINGS acknowledgements, 16 RST_STREAM
  frames) counted the answers one read caused, so a healthy burst (five PINGs, or 21
  uploads of which 17 are refused) ended the connection with ENHANCE_YOUR_CALM. At a bound
  `receive()` now stops before the next frame (`receive_result::control_due`,
  `connection::control_due()`) and the server and client write the answers before they
  read on; a caller that reads on without writing is ended as before.
- Fixed: a `header_table_size` larger than the decoder's storage was advertised and then
  capped silently, so a peer that used it got COMPRESSION_ERROR. The decoder's dynamic
  table now grows from the heap (`storage_view::memory`, the general heap by default) as
  the peer fills it, up to the size advertised; a refused growth ends the connection with
  COMPRESSION_ERROR, counted in `stats::table_refusals`. `connection_storage` loses its
  `DecoderTable` argument, `storage_view` its `decoder_table` and `decoder_slots`, and the
  decode buffer the table's capacity it held as scratch (an entry that does not fit is
  decoded again into a heap block). `hpack::dynamic_table` gains a growing constructor;
  `insert` returns whether it could; `hpack::error::no_memory` is new.
- Fixed: frames in flight on a stream we reset were ignored only for the last 32 resets,
  fewer than the 100 streams a peer may open, so late DATA ended the connection. The
  resets are kept in a ring in `connection_storage` (`storage_view::resets`) of the stream
  table's size plus `resets_owed_bound`, which also holds the owed RST_STREAM frames; a
  view with fewer starts failed.
- Fixed: a 431, 413 or 503 answered to a request still arriving was written without
  making room first, so after heads that nearly filled the output buffer it became
  RST_STREAM INTERNAL_ERROR. Every HEADERS and DATA event now makes room before it is
  handled.
- Fixed: a stream window raised by `initial_window_size` took effect for incoming DATA
  only at the peer's acknowledgement, so DATA a peer sent under it before its ACK reached
  us was a FLOW_CONTROL_ERROR. A raise applies from when our SETTINGS is sent, a lowering
  still at the ACK (RFC 9113 6.5.3).
- Fixed: `server_config::max_request_buffers`' comment, the README and the usage guide
  said it kept one client from taking `conn_pool` from the others; it counts buffered
  bodies only. They now state the pulled bodies' bound: at most `body_buffers + 1`
  buffers per stream, its concurrent streams' worth per connection.
- Changed: a server's graceful shutdown sends two GOAWAY frames (RFC 9113 6.8): one of
  2^31-1 and a PING, then at the PING's ACK, or a second `shutdown()`, the final one with
  the last stream received; `going_away()` is true from the final one, and
  `shutting_down()` is new. The server waits for the ACK at most `linger` once stopping,
  refuses a stream opened in between with REFUSED_STREAM
  (`server_stats::refused_stopping`, new), and a connection it closes at once sends the
  final GOAWAY alone. A client's shutdown is one GOAWAY, as before.
- Usage guide: a connection's state is 107,936 bytes (GCC 14, the station over TCP; it was
  115,576), its HPACK table on the heap beside it.

- Changed: a told handler (`response_written`) is told every stream that ended before a
  flush after that flush, however many: the held ids are a table from the connection's
  memory, grown as needed, where eight were held and the rest told a flush early. Only a
  stream that finds the table full and the memory refusing is told early now.
- Usage guide unchanged: the hook and when it is called are as the guide describes.
- Fixed: a received TE's "trailers" is matched in any case, a token (RFC 9110 10.1.4), and
  a request's `:scheme` and `:authority` are checked against RFC 3986's syntax (3.1, 3.2;
  RFC 9113 8.3.1), malformed otherwise, as http3's are (`detail/fields.hpp`, mirrored
  in http3's). Usage guide unchanged: no interface changed.

- Changed: a server's stream error on a stream the peer opened whose response has not
  ended (open, or half closed by the peer) spends `config::reset_budget` as the peer's own
  reset does (MadeYouReset, CVE-2025-8671): a peer that makes us reset its requests is
  ended with ENHANCE_YOUR_CALM past the budget, counted in `stats::rapid_resets`. A reset
  on a stream already answered, a refused stream and a client's resets spend nothing.
- Fixed: a request whose `:path` is "*" with a method other than OPTIONS, and one whose
  `:authority` holds userinfo for http, https or CONNECT, are malformed, a stream error
  (RFC 9113 8.3.1); both were accepted.
Usage guide unchanged: the reset budget and the request checks are below what its
examples and failure table show.
- Tests: `http2_edges_test` (10 cases) for the survey rows other suites test, beside new
  rows of `http2_connection_test`'s request and response tables and a PING-order case in
  `http2_window_test`.
- Added: `server_config::window_timeout`, a deadline for a response waiting for
  flow-control window with no DATA of it sent, with no default (zero: none). Past it the
  stream is reset (RST_STREAM CANCEL), a streaming handler still writing stopped, the
  buffers given back, counted in `server_stats::window_timeouts`; each DATA frame sent
  restarts it, so it bounds a stall and not a whole response. The web hosts set it to
  HTTP/1.1's `write_timeout`; the usage guide's example sets it. Known hazards: "A
  response held back by its stream's window has no deadline" removed; "No window deadline
  unless one is configured" and "A slow reader of a response is bounded per window update
  only" named.
- Fixed: a streaming handler's write that finds no `resp_pool` buffer is answered at once
  and counted in `server_stats::no_response_buffer`: 503 when the handler returns, if the
  head has not gone out, else the stream reset (INTERNAL_ERROR) while the handler still
  runs. Before, the stream was neither ended nor reset and the client waited for
  `read_timeout`. Known hazard removed: "A streamed write that finds no response buffer is
  not answered". The usage guide's failure table and its "Where it stands" follow.

- The usage guide's station answers HEAD as GET without a body (RFC 9110 9.1), and its
  comments say what a write's false means on every server: the handler is shared with
  `http3`'s guide (`libraries/net/http3/examples/station.hpp`).

- Added: the usage guide (USAGE.md) and its examples: a weather station served over
  HTTP/2 and HTTP/1.1 by one streaming handler (`examples/http2_first.cpp`, asked by
  curl), and asked by this library's client over simulated streams
  (`examples/http2_test.cpp`). The interop servers moved from examples/hello.cpp and
  examples/stream_hello.cpp to `tests/http2_hello_server.cpp` and
  `tests/http2_stream_hello_server.cpp` (their targets unchanged); the per-test evidence
  moved from the README to `tests/README.md`.
- Known hazards (README): Buffered and awaited handlers get whole bodies.
- Known hazard named: a streamed write that finds no response buffer is not answered
  (found by the guide's reader; the stream waits for `read_timeout`).
- Added: a handler's `response_written(std::uint32_t)` is told each stream once its last
  frame (END_STREAM, or the reset of an orphaned task) has been written to the transport,
  up to eight streams held for one flush (past that they are told a flush early), and
  `stream_started(std::uint32_t)` each call's stream before the call (decision 0108 item
  24's shape). A handler without them compiles to the same code.
- Added: `server_config::request_timeout`, a whole-request deadline from a request's
  HEADERS to its END_STREAM, with no default (zero: none). Past it a buffered body is
  answered 408 and its stream ended (RST_STREAM NO_ERROR), a pulled body fails its reader
  with `timed_out` (408 before the head); counted in `server_stats::request_timeouts`.
  Known hazards: "No whole-request deadline unless one is configured" replaces "No
  whole-request deadline"; "A response held back by its stream's window has no deadline"
  is named.
- Changed: a streaming handler's `response_stream::add_field` takes any number of fields
  (past `inline_fields`, into the response's memory, as `http::response`'s); it refused
  them until a trailer had been added.
- Added: `client_response::order`, when each response of an exchange completed (from 1).
- Added: a streaming handler's response trailers (`response_stream::add_trailer`, which
  refused each) are sent after its body as a HEADERS frame with END_STREAM (RFC 9113
  8.1), copied into the response's memory, any number of them; a section over
  `response_room` or one HTTP/2 cannot carry resets the stream (`oversized_heads`).
  Dropped for a response without content.
- Added: a streaming handler that asks for the peer (`http::peer_streaming_handler`) gets
  it, as a buffered one does.
- Added: ALTSVC frames (RFC 7838 4). A handler with `alt_svc()` (`alt_svc_handler`) has
  its Alt-Svc value sent once per connection on stream 0 before a response's HEADERS, for
  the origin `https://` and the first announceable request's `:authority`;
  `frame_type::altsvc` and `write_altsvc` in `frame.hpp`, `max_altsvc_authority`. A
  received ALTSVC is ignored, as before. A handler without the member compiles to the
  same code.

- Changed (decision 0125 item 1): HPACK's integers, string literals and Huffman code moved
  to `field-coding` (`vtr/field_coding/integer.hpp`, `huffman.hpp`), which QPACK shares:
  `hpack::encode_integer`, `decode_integer`, `integer_size`, `huffman_*`, `string_size`,
  `encode_string`, `lower` and `equal_lower` are `field_coding::`'s now, and their tests
  are `field_coding_test`'s. HPACK's behaviour is unchanged.
- Changed (decision 0124 item 1): a buffered request's body longer than its buffer is
  gathered into the stream's arena up to `limits.max_body` (was 413; memory refused: 503,
  `arena_refusals`); a buffered response written past its response buffer is sent from
  its further buffers as DATA to its end; any number of added fields go in one HEADERS
  (a list past the stack's table takes one from the response's memory). The request
  head's 64 Ki field-count check is gone (counts are 32-bit; `max_header_list_size`
  bounds them). The response head's code moved to `detail/server_answer.hpp`.
- Changed (decision 0124): `serve()`'s accept loop takes its failure path from
  `io::accept_gate` (`server_stats::accept_gate`), as http's: no descriptor free waits for
  a connection's end, memory keeps the counted `accept_backoff`.
- Changed: a refused coroutine frame fails one connection, not the process (decision
  0124): `serve()` closes a connection whose task's frame, or a later frame it needs, is
  refused, counted in `server_stats::frame_refusals`. Added a `serve()` overload taking
  the connections' frame allocator.

- Changed: a dry `conn_pool` is answered at once, never waited out (decision 0124): a
  connection that finds no pair of buffers, or a request no output buffer, closes
  (`no_buffer`); a request that finds no body buffer is refused with REFUSED_STREAM, and
  a pulled body's DATA that finds none fails the body, answered 503 before the head
  (`refused_no_buffer`). DATA is parked only for its stream's own window.
- Removed: `server_stats::buffer_waits` and the web hosts' `h2.buffer_waits` counter.
  Known hazard renamed: "A dry pool stalls the connection" is now "Parked DATA stalls
  the connection".
- Changed: a streaming handler's throw before its head is answered by the handler's
  `failure_response` too (decision 0105 item 1), with a content-length; the bare 500 stays
  when no response buffer is free (counted in `no_response_buffer`), the answer forwards
  a body, or the handler had called `abort()`. A throw after the head still resets the
  stream.
- Added: http's mixed handler kind (`http::mixed_handler`, decision 0117 item 1), chosen
  per request at its HEADERS; `response_stream::stop()`. A handler without `streams`
  compiles as before.

- Fixed: the server read a request's head after a handler that took the stream's arena
  had freed it (a use-after-free): whether the request is HEAD is read when its HEADERS
  arrive (for the answer and a streaming response's dropped writes), a take is recorded
  (`http::request::take_arena`, `body_reader::take_arena`), and after one `on_failure`
  and `failure_response` get an empty head and a pulling handler's trailers are not
  written into the head.
- Fixed: `serve()` given no `arena_memory` kept one in its own frame, which went when the
  listener closed while its connections still ran; each connection now has one of its
  own, as `serve_connection` without one already had.
- Breaking: `client_response::arena` is an `alloc::arena*` (decision 0114 item 9.5), in
  place of an `alloc::arena_ref`: a response's fields go into the caller's arena through
  its inline bump. With none (nullptr) a response with fields fails as `too_large`.
- Breaking: each stream's request arena is an `alloc::arena` over the composition's
  `alloc::arena_memory` (decision 0114): `server_connection`, `serve` and
  `serve_connection` take an `alloc::arena_memory&` in place of an `Arenas` source (or
  make one over heap pages); `default_arenas` is gone. A refusal of the memory for a
  request's head or trailers is answered 503 (`server_stats::arena_refusals`); 431
  (`too_large`) is only for fields over the limits.
- A handler that asks for the connection's peer (`http::peer_handler`,
  `vtr/http/peer.hpp`) is called as `h(rq, rs, peer)` when the connection's stream knows
  it, buffered and awaited alike, as the HTTP/1.1 server does.
- `prepared_head<H>`, the HPACK image of an `http::head_type`: the server sends a
  response that uses `http::prepared_head<H>` as it when its handler lists `H`
  (`prepared_heads`), rather than encoding the lines field by field.

- The server takes http's streaming handler kind (`stream(head, body, out)`, through
  `server_connection::body_reader` and `response_stream`) and a pulling awaited handler
  (`http::pulling_handler`): the request body reaches the handler as its DATA arrives,
  through at most `body_buffers` connection buffers per stream, and the stream's window
  reopens only as the handler reads. `connection::consume` splits into
  `consume_connection` and `consume_stream`. New counts: `server_stats::parked`,
  `parked_resets`. `http2_stream_hello` runs h2spec and curl against a streaming handler.
- A stream's run coroutine's promise derives from `vtr::async_frame` (decision 0107
  item 1), so the handler tasks it awaits can be walked through it; two words per
  stream's frame.
- Content-Length read (still at most 19 digits) and the server's written with
  `charconv`: `http2` depends on `charconv`. `:status` keeps its three in-place digits.
- A request's head says HTTP/2 (`version_major` 2), so a handler's access log names it.
- `connection::receive(in, in_full)` takes a frame longer than the caller's full input in
  pieces (DATA as several data events, field blocks gathered, SETTINGS entry by entry,
  long GOAWAY debug data and unknown frames skipped), so the server's connection buffers
  need not hold a SETTINGS_MAX_FRAME_SIZE frame: the input takes
  `connection::min_full_input` octets, the output `response_room` plus 64.
- The server gives its output buffer back to `conn_pool` before a read that finds
  nothing to send, and waits (`buffer_waits`) for it and for a request body's buffer up
  to `read_timeout` rather than refusing at once; `server_stats::buffers_peak` counts the
  most one connection held.
- A connection that finds the pool dry waits for its two buffers (back-pressure, counted
  in `server_stats::buffer_waits`) until `idle_timeout`, instead of closing at once.
- The server takes http's awaited handler kind (decisions 0102, 0108 item 16): each
  stream's handler a child task with its frame from the default pool, at most
  SETTINGS_MAX_CONCURRENT_STREAMS at once, stopped on RST_STREAM, the connection's end
  and the server's stop; a reset stream's answer is dropped, and a stream past the slots
  is refused (`refused_no_slot`). No frame is a 503 (`no_frame`). Reads have no deadline
  while a handler runs.
- The handler boundary (decision 0096 item 19) for both kinds: a throw is answered 500,
  or by `failure_response`, after `on_failure`; counted in `handler_failures`.
- A handler's `always_fields()` (`http::fielded_handler`, decision 0108 item 17): http's
  prepared set, on every response; none, no code.
- `server.hpp`'s template bodies moved to `detail/server_impl.hpp`.
- A handler's `unix_time()` may return `std::optional<std::int64_t>` (http's
  `dated_handler`): no `date` field while it is empty (decision 0108 item 10).

- `default_arenas` is built from the `server_config` and adds `limits.handler_room`
  (1024 bytes by default) for the handler (decision 0100 item 6). The tests' arena
  sources are `vtr/allocators/testing/arenas.hpp`'s.
- Each request has an arena from an `alloc::arena_source` (`server_connection`'s new
  last template argument; `serve` and `serve_connection` take one after the stop token;
  `default_arenas`, twice `max_header_list_size` plus 256 octets, when none is given):
  the head, with a body or without, and the trailers are copied into it when they
  arrive, and the handler allocates from it or takes it. The rebuild of a body request's
  fields into the request buffer is gone: that buffer holds the body only. No arena is a
  503 (`server_stats::no_arena`); an arena too full, 431. The client's responses take
  the caller's arena (`client_response::arena`) for their fields and trailers, now
  `client_response::fields` and `trailers` in place of the `field_storage` text; one too
  full fails the response as `too_large`.
- The adapter follows http's field entries (no `max_fields`): a request without a body
  points its head at the decoded field list; one with a body rebuilds its fields in the
  request buffer's spare room when it completes (431 when they do not fit), its field
  count stored in 16 bits. `server_config::valid` no longer checks a field limit.
- A `valid()` on `config`, `server_config` and `client_config`, refused where it is
  used: a `connection` with an invalid config starts failed and writes nothing (not even
  SETTINGS outside RFC 9113 6.5.2's ranges), `serve()` returns at once, a server
  connection closes its stream at once (the new `server_stats::invalid_config`), and
  `client::exchange` sends nothing and fails every response.
- Tests renamed `tests/http2_*.cpp` (the ctest names are unchanged); README to the
  `Names:` line and the fixed headings.
- `tests/mutations.json`: fourteen entries named `src/connection.cpp` after its split
  into `connection_*.cpp` and no longer applied; each names its file again.
- Decision 0093 (arming a timer cannot fail): `server_stats::timer_failures` and
  `client_stats::timer_failures` are removed; the linger loop no longer checks the
  deadline's `active()`.

## 0.1.0

Experimental. Decision 0048.

- HPACK (RFC 7541): integers, Huffman both ways, the static table, a dynamic table in
  caller storage, a decoder that bounds its work and reports (without storing) lists over
  its limit, an encoder that lowercases names and announces table size changes.
- The HTTP/2 connection (RFC 9113) for either role, sans-I/O over caller storage: every
  frame type with its connection and stream errors, SETTINGS synchronization, flow
  control to 2^31-1, CONTINUATION, request and response validation, GOAWAY, and abuse
  limits (CONTINUATION floods, oversized blocks, rapid reset, PING, SETTINGS and control
  frame floods) ending the connection with ENHANCE_YOUR_CALM.
- Extensible priorities (RFC 9218): the Priority field and PRIORITY_UPDATE, a scheduler by
  urgency with incremental streams round robin; RFC 7540 priority signals ignored.
- Prepared HPACK header sets, at compile time or into caller storage.
- Server and client adapters over any byte stream and timer service, cleartext with prior
  knowledge; the server calls the buffered HTTP/1.1 handler type.
- Known hazards: whole bodies are buffered; no whole-request deadline.
