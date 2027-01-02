# Changelog: http3

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Fixed: a client that reset its requests at once had any number of handlers running,
  whatever `quic::config::max_streams_bidi` said: one whose handler still runs counts now.
  A whole request that was stopped while it waited for QPACK's inserts kept its record
  until the connection's end, where `stall_timeout` was off. And each packet of a client
  woke every handler that waited in a flush, also one that brought nothing for it.
  Usage guide unchanged: its limit is the same number.
- Changed: a connection has any number of requests at once, each found by its stream's ID
  in a tree, and no event, packet or look at the deadlines goes over those that have
  nothing to do with it. `quic::config::max_streams_bidi` is the limit where a program
  sets one.
- Changed: without memory the program ends (decision 0295), in a handler too: a
  `std::bad_alloc` that it throws is no 500, and a request that finds no memory, no
  response buffer or no frame gets no 503. `server_stats::refused_connections`,
  `refused_requests`, `no_frame` and `no_response_buffer` stay 0.
- Changed: small writes of streaming handlers that are busy at once share datagrams, as
  they share HTTP/2's buffer: what fills none waits while the tasks that are ready run
  once. Ten streams that write 20 pieces of 50 bytes without a pause take 10 datagrams
  instead of 20, and 1 MiB in pieces of 16 KiB some 903 instead of 989.
  `write(bytes, io::write)` sends at the connection's next turn, as every write did.
  `server_connection::respond_head` and `respond_data` take a level, `io::flush` unless
  told otherwise, and `send_now()` sends what waits.
  Usage guide unchanged: a handler writes as before.
- Fixed: a streaming handler whose head couldn't go (larger than the client's
  SETTINGS_MAX_FIELD_SECTION_SIZE, which a client may set to 100 octets; more than 64
  fields; no memory) was answered while it still ran, and its request was freed under it.
  The client has its answer now when the handler has returned.
- Fixed: a request whose body was not read to its end (a 403, `abort()`, a throw, a client
  that cancelled) could keep one of the client's streams for good, and after eight the
  client could send no more on that connection. The client is told to stop sending
  (STOP_SENDING), and what has arrived, or still does, is dropped.
  Usage guide unchanged: it says already that an upload does not hold the stream.
- Fixed: a send that the socket never ended held the server's end for good.
  `server_config::last_words` bounds that too, and takes the datagram back.
  Usage guide unchanged: its server ends with its client.
- Fixed: `write()` and `flush()` said true when the client's malformed body had ended the
  stream under them, and its octets with it. They say false, and the client hears of the
  reset at once.
- Fixed: a `flush()` said true while the response's end behind `finish()`, or what QPACK's
  encoder stream says for the head, had not gone; on a busy connection it took several
  turns too many to say so.
- Changed behaviour: from `serve`'s stop on a new client is refused (CONNECTION_REFUSED),
  and `serve` returns when each connection's CONNECTION_CLOSE has gone, at the latest
  `server_config::last_words` after `drain_timeout` or the cut. It waited for every
  closing period, which a client could make long, and for clients that came meanwhile, one
  after the other for ever.
  Usage guide unchanged: its server ends with its client.
- Changed: a response whose head finds no memory is answered with 503. Before, its stream
  was reset without a word. When the 503 finds none either, it still is.
- Added: `server_config::cut` ends the time of `drain_timeout` at once: for a program that
  doesn't wait so long at its end. `serve`'s second token, which tells the handlers, is
  called `stop` now; it means what it did.
  Usage guide unchanged: its server ends with its client.
- Changed behaviour: a streamed response's `flush()`, and a write with `io::flush`, return
  true when the packets with all that was written are with the socket (decision 0293).
  They returned at once, before anything had gone. A flush can wait for the client now:
  for at most `write_timeout` from the last octet that went, then the stream is reset.
- Fixed: a handler whose `body.read()` the server's end cut short, and which then
  returned, sent what it had written until then as a whole answer: a part of an echo, or
  an empty 200, so its client took the upload for arrived. It is answered with 503 now, or
  reset when its head has gone, as over HTTP/2. What it writes after the failed read
  stands, and so does its `finish()`; but one without a word behind a read that failed
  otherwise is answered with that failure's status (408, 413, 503).
  Usage guide unchanged: none of its handlers reads a body piece by piece.
- A handler whose `stream` takes `http::room_stream auto& out` (`vtr/http/room.hpp`,
  decision 0294) needs a second one with `http::plain_stream auto& out` here: HTTP/3's
  responses give no rooms yet, and the server says so when it is compiled.
  Usage guide unchanged: nothing that it shows is written so.
- Fixed: a streaming handler that declares a `content_length` and writes nothing had it sent
  as 0. A HEAD has the length that was declared, and any other response is reset, as one that
  was cut short after its head.
- Added: a streamed response's writes take a level, as in HTTP/1.1 and HTTP/2. None
  changes anything: every piece goes to QUIC at once (decision 0293).
- `server::serve(endpoint, ending, cut, watch)`: the watch of the other overload, also for
  a handler with an object for each request.
- A watch with `may_go_on(connection)` is asked before each turn, and can refuse a client
  before any request of it reaches the handler. `testing::client::at_once` sends its
  requests with the end of the handshake, as browsers do.
Usage guide unchanged: `web::serve` uses it, for a limit that several cores share.
- A handler with a member type `for_one` has an object of that type for each request
  (`handler_for_each`), as HTTP/2's server gives it; it goes when QUIC has taken the
  response. A handler without one is served as before.
- `server::serve(endpoint, ending, cut)` for such a handler: at `ending` GOAWAY, and the
  streaming handlers stopped; the awaited ones go on until `cut`.
- The refusals of a request with an object (408, 413, 503) are in the words of a handler
  that has `refusal_response`.
- Fixed: a request whose body found no memory while its head waited for QPACK, or was
  offered to the caller already, ended the whole connection, and in one case its body was
  lost without a word. That request alone is refused now (H3_REQUEST_REJECTED, or
  H3_INTERNAL_ERROR in a read of its body).
- A handler with `request_times()` has a request that does not arrive in time answered 408
  (`server_connection::expire_arriving`, `arrival_limits`), and its server sends a PING to
  each client that has a request open and is quiet: QUIC's idle timeout then ends a client
  that has vanished, and none that waits. A handler without it is served as before.
- Known hazard, new in the README: "Without `request_times` a request may take as long as
  its client likes".
- Usage guide unchanged: its handlers keep nothing for a single request, and its server
  ends with one signal.
- Over QUIC connections with memory on demand (`quic/connection_memory.hpp`): a response
  for which there is no ring is reset with H3_INTERNAL_ERROR. Its own streams (control,
  QPACK) send from the QUIC connection's small rings; a connection in a storage without
  these (`SmallRings` below 3) is closed when they get no ring. A response that waits for
  room has its ring and keeps it.
- Usage guide unchanged: its programs answer through `server`, whose calls are the same,
  and give each connection its own memory.
- Fixed: when there was no memory for a coroutine of the QUIC driver, `serve` threw and the
  server ended for all its connections. While it serves, the driver asks for none now.
- Fixed: `serve` did not return after a stop when the last connection's slot went, in its
  closing period, to a new client that was then refused (no TLS session, no entropy).
- The guide's server tells TLS and QUIC what the processor has for AES
  (`net::system_network::crypto_features()`).
- An answer, a refusal, a read of a request's body and a handler's end give a turn to
  their own QUIC connection, no longer to every one the server holds.
- No turn of `server` looks through its connections: a turn finds its
  connection's state without a search (`quic::connection::user`), the timer for
  `stall_timeout`, `idle_timeout` and a stop gives a turn to those that are due alone, and
  `max_connections_per_address` counts in a tree of addresses. Only a stop and its end
  still turn every connection. The state of a connection whose slot another client takes
  goes at that moment, not at the next turn. Over a real socket
  (a program like `examples/http3_first.cpp` with more slots and AES-NI, 2,000 requests a
  second for five seconds, on a busy PC) a request took 43,700 instructions with 100
  connections and 48,400 with 10,000.
- `max_connections_per_address` takes a record of an address from the server's heap; a
  connection for which there is none is closed (`refused_connections`).
- Fixed: a response whose head the heap refused is reset at once, not when its handler
  ends.
- Usage guide unchanged: no call and no answer differs.
- `server_config::idle_timeout` (off unless set, as `stall_timeout`; HTTP/2's is 30 s by
  default): a connection no request uses for that long (`server_connection::idle`: none
  open, everything sent on request streams acknowledged, so a response still in QUIC's
  stream buffer is a use) gets a GOAWAY, counted in `server_stats::idle_closes`, and
  unless its client closes it, a close (H3_NO_ERROR) one `idle_timeout` later: a
  connection kept alive by PINGs no longer holds its slot.
- `stall_timeout` times what QUIC's stream buffer holds of a response too: octets QUIC has
  taken and the client has not acknowledged wait like those queued here, each one
  acknowledged restarting the deadline, and an answered request's record stays until its
  response is acknowledged while the deadline is set. The known hazard **Many addresses
  that each keep taking can hold every slot** now says there is no minimum rate.
  Usage guide: its table of answers has the idle row and the stall row's new wording, and
  the gap it named for connections no request uses is gone.
- A stop closes a connection (H3_NO_ERROR, `server_stats::acknowledged_closes`) once its
  client has acknowledged the GOAWAY and every answer to a request the GOAWAY let in
  (`server_connection::answers_acknowledged`, over quic's `send_acknowledged`), and a
  closing period after it (three PTOs, quic's `closing_period`, RFC 9000 10.2; never past
  `drain_timeout`), so a client stack that drops unread data at CONNECTION_CLOSE has
  handed its application every octet first, and so a
  client that keeps its connection after its last answer no longer holds the stop for
  `drain_timeout`; a request still unanswered keeps it to `drain_timeout`, as before.
  Usage guide: the gap it named is gone, and its table of answers has the new row.
- Host is compared with `:authority` by http's `detail::same_authority`, one copy that
  http2 links too, in place of this library's own (no change on the wire).
- With `VTR_ASYNC_FRAMES` (coro's full tier, decision 0107 item 4) the server's own
  coroutines enter the running frame when they start and leave it when they end.
- Usage guide unchanged: nothing a server does or sends changes.
- Fixed: a buffered or awaited handler's response without content (a HEAD's, a 1xx,
  204 or 304) whose handler wrote a body was reset with H3_INTERNAL_ERROR after its head;
  it is now its head alone, as http2's (`server::answer`).
- Fixed: a request stream whose reading is abandoned (retired after an early answer,
  released, swept, reset, answered here, stopped by the peer) writes one Stream
  Cancellation (RFC 9204 2.2.2.2), a section seen or not; only three paths did, and only
  with a section unread, so the peer's encoder kept entries pinned for the connection's
  life (`server_connection::abandon_reading`). A request its caller still holds, reset by
  the peer or by `reset()`, cancels at the reset, not at its release.
- Fixed: the peer's STOP_SENDING while a request's section waited on QPACK no longer lets
  the section's decoding offer the request.
- Fixed: a blocked section refused its decode scratch on a retry kept its blocked slot,
  and the next retry closed the connection with QPACK_DECOMPRESSION_FAILED; it is now
  answered 503 with the slot given back.
- Changed: a blocked section is decoded again only once the decoder's insert count reached
  its Required Insert Count, read from its prefix before any scratch is taken; each
  encoder-stream read took a scratch block per blocked stream.
- Fixed: a request's Host is compared with its `:authority` after RFC 3986 6.2's
  normalization (RFC 9113 8.3.1, as 4.3.1 asks): the host in any case, percent-encoded
  unreserved octets decoded, the scheme's default port the same as none; byte for byte,
  `Host: A` against `:authority: a` was refused.
- Changed: `server_connection::respond` and `respond_head` take a final status, 200 to
  599, and panic on any other (a contract violation): a 1xx ended the stream after an
  interim head (RFC 9114 4.1), and a status past 999 was written cut to three digits.
  `server`'s handlers were already held to 200 to 599 (`invalid_status`).
- Usage guide unchanged: its handlers answer GET, and no example holds a blocked section.

- Added: a handler with `stream_started(const quic::connection&, stream)` is told each
  call's connection before the call, and a `serve` watch with `sent(connection)` is told
  after each turn's packets went; a handler or watch without them compiles to the same
  code.
- Usage guide unchanged: the guide's tasks do not log a connection's requests.
- Changed: `server::drain` closes a connection at its drain deadline without first moving
  its clock (`on_timeout`): quic's close now starts its closing period at the next send.
  http2's copy of the field checks now has the `:scheme` and `:authority` syntax too.

- Added: the usage guide (USAGE.md) and its examples: a weather station served over HTTP/3
  on io_uring with TLS 1.3, its certificate and key from files, asked by curl over HTTP/3
  (`examples/http3_first.cpp`, with `http2`'s guide's handler in `examples/station.hpp`),
  the same handler tested over simulated datagrams (`examples/http3_test.cpp`), and
  `server_connection` driven from a loop of one's own, a response in steps
  (`examples/http3_connection.cpp`, which replaces examples/hello.cpp as the footprint
  gate's program). The per-test evidence moved from the README's Verification to
  `tests/README.md`.
- Known hazard named: a refused 503 that cannot be sent holds its request (its record and
  arena until the connection ends), found by the guide's reader; open in phase 11.
- Known hazard named: a streaming handler's invalid status goes out as set (no 500, not
  counted in `invalid_status`), found by the guide's second reader; open in phase 11.
- Known hazard named: a slow client can hold its slot, and one address every slot; open
  in phase 11.
- Known hazard named: a stop sends no GOAWAY; open in phase 11.
- Fixed: a refused 503 that cannot be sent no longer holds its request. A request refused
  at its start (no run record, response buffer or task frame) whose 503 the heap refuses
  too is released with its stream's reset, its record and arena with it
  (`http3_server_bounds_test`); the known hazard is removed. The server tests' bench moved
  to `tests/http3_server_scenario.hpp`, shared by both server test files.
- Fixed: a streaming handler's status outside 200 to 599 is answered with a bare 500 and
  counted in `invalid_status`, whether the handler writes first (the write then fails)
  or writes nothing, as `http` and `http2` answer it; before, it went out as set (0 as a
  head without `:status`, 100 as the final head) or reset the stream. The known hazard is
  removed (`http3_server_test`, "a streaming handler's status outside 200 to 599 is
  answered 500").
- Added: `server_config::stall_timeout`, a response whose queued octets QUIC takes none of
  for that long is reset (H3_REQUEST_CANCELLED), counted in `stall_timeouts`, each octet
  taken restarting it (`server_connection::expire_stalled`, event_kind::stalled for a
  claimed request; one server timer); and `server_config::max_connections_per_address`,
  a connection one past it from one address closed at its handshake's end
  (H3_EXCESSIVE_LOAD), counted in `address_refusals`, only handshakes done counted. Both
  off by default. The test client's `read_budget` makes a slow or stalled client. Known
  hazard narrowed: a slow client can hold its slot, and one address every slot, is now
  that many addresses that each keep taking can hold every slot.
  Usage guide: its frictions and the table of what a client gets say what is now.
- Fixed: `serve`'s stop now drains (RFC 9114 5.2): each connection is sent a GOAWAY
  naming the first request stream not taken, so a later request is refused and those
  taken go on with their handlers (whose stop now comes at the drain's end, not at
  serve's stop); a connection whose handshake ends after the stop is closed
  (H3_NO_ERROR); a connection its client leaves open is closed at the new
  `server_config::drain_timeout` (5 s; H3_NO_ERROR), counted in `drain_closes`; `serve`
  returns once every QUIC slot has ended. The known hazard "A stop sends no GOAWAY" is
  removed (`http3_server_stop_test`). The test client keeps the server's GOAWAY
  identifiers (`goaways`).
- Fixed: a request head's :scheme and :authority are checked against RFC 3986's syntax,
  an http or https :authority with userinfo and a :path that is neither path-absolute nor
  "*" are malformed, and "*" is OPTIONS' alone (RFC 9114 4.3.1; RFC 9110 7.1); TE's
  trailers is compared without case, in a head and in trailers (RFC 9110 10.1.4). Before,
  these were checked only as visible ASCII, and "Trailers" was refused.
- Fixed: a stream the peer resets is freed, so its credit goes back to the peer (RFC 9000
  4.6): the reset is read, and an unclaimed request's sending side is reset in turn
  (H3_REQUEST_CANCELLED). Before, a reset untyped unidirectional stream or request stream
  was held until the connection's end, and a peer that reset as many as the stream limit
  could open no more (`http3_streams_test`).
- Added: `http3_streams_test`, the survey's rows other implementations' suites send. The
  connection test's `echo_path` and `closed_with` moved to `tests/http3_fixture.hpp`, with
  a `trickle` that sends a stream an octet at a time.
- Fixed: a response section past the peer's SETTINGS_MAX_FIELD_SECTION_SIZE is not sent
  (RFC 9114 4.2.2): the call fails as a refused heap's does, counted in the new
  `stats::oversized_sections`. Before, it was sent whatever its size.
- Fixed: the encoder inserts nothing while its stream holds instructions QUIC has no
  credit for (RFC 9204 2.1.1.1): a peer that reads none no longer grows the queue. Before,
  each response could insert, and the encoder stream's queue grew without bound.
- Added: `config::decoder_backlog` (default 4096 octets): the decoder stream's
  instructions held while QUIC has no credit for them; past it the connection closes
  with H3_EXCESSIVE_LOAD (RFC 9204 7.3). Before, the queue grew without bound.
- Fixed: a request with a 100-continue expectation and its content still to come is sent
  100 (Continue) at its head (RFC 9110 10.1.1). Before, a client that waits for it before
  sending the body waited its own timeout.
- Usage guide unchanged: the new limit and count are in the README's Limits; the guide's
  programs use the defaults and do not read the stats.

- `server::serve(ep, stop, watch)`: the same serve, and after each turn of a connection
  `watch.turned(conn)`, so a host can follow each connection's handshake (web-host's
  `h3_handshakes`) with no hook in quic; `serve(ep, stop)` is unchanged.
  Usage guide unchanged: a host's seam, which an application does not call.
- Trailers both ways (RFC 9114 4.1): a request's trailer section is checked as a head's
  fields (a pseudo-header field in it is H3_MESSAGE_ERROR, 4.3; past the section limit
  431; memory refused 503) and kept as the head's `trailers()`, which a pulled body's
  reader gives once the body ended; `server_connection::respond_trailers` ends a response
  in steps with a trailing HEADERS frame, and a streaming handler's `add_trailer` (four
  inline, then the response's `http::response_more`) sends them. A streaming response's
  `add_field` past its inline fields now grows into the server's memory instead of
  refusing. `testing::exchange` gains `trailers` and `response_trailers`.
- `http3_server_fuzz`: the server connection over quic's in-memory harness, fed what a
  client writes on its request, control, QPACK and other unidirectional streams.

- A streaming handler that asks for the peer (`http::peer_streaming_handler`) gets the
  QUIC connection's remote address.

- `server`'s fourth template argument, `Frames` (default `alloc::default_pool`), is the
  handler tasks' frame source, a constructor argument after the counters; a refused frame
  is 503 at once (`no_frame`). `tests/freestanding/http3_probe.cpp` builds the server
  template on every freestanding preset, the 32-bit ones included.

- Pulled request bodies: `config::offer_heads` offers a request at its head and
  `server_connection::read_body` reads its body as it arrives, QUIC's stream credit
  following the reads (`body_piece`, `event_kind::body`, `body_pulled`, `gather`); a
  request answered before its body ended is refused the rest with STOP_SENDING
  (H3_NO_ERROR). `server`'s pulling, streaming and mixed kinds use it: their handlers
  read the body as it arrives, a stalled reader holds the client back, and a pulled body
  past `max_body` is 413, one that stops arriving for `server_config::read_timeout` 408
  (`server_stats::oversized_bodies`, `read_timeouts`). A mixed handler's request it does
  not stream is gathered first. `testing::client` gains `unsent()`, `open_ended` and
  `stop_code` (a STOP_SENDING with H3_NO_ERROR no longer ends an exchange).

- `server_stats::protocol_answers`: the requests the connections answered without the
  handler (413, 431, 503) or reset for a stream error, added after each connection's turn
  and when its state goes (decision 0116 amendment A6 shows it in `/metrics`).

- First version (decision 0125 items 4 to 7 and 10): RFC 9114's frames, settings and
  error codes, and a sans-I/O server connection over `quic::connection`: the control
  and QPACK streams, request streams decoded through `qpack` into `http::request_head`,
  responses encoded, every connection and stream error with its code, 413, 431 and 503
  answered without the caller, GOAWAY. Server only, no push.
- Responses in steps (`respond_head`, `respond_data`, `pending_output`, `reset`,
  `release`); a request `poll` offers stays claimed until released, its reset reported as
  `event_kind::reset`.
- `server` (decision 0125 item 8): `http`'s handler kinds over `quic::driver`, and
  `testing::client`, a hosted HTTP/3 client for tests and twins.
- An http or https request with neither :authority nor Host, or with an empty one, is
  malformed (RFC 9114 4.3.1), reset with H3_MESSAGE_ERROR; h3spec found it served.
