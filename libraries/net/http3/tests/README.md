# http3's tests

What each test checks; the README's Verification is the summary.

## Unit tests, over quic's in-memory harness

- `http3_frame_test`: frames found at every cut of the input, a cut header held, SETTINGS
  written and applied once each with HTTP/2's reserved identifiers refused, one-integer
  payloads.
- `http3_connection_test` (a scripted client): the streams and SETTINGS; GET, HEAD, 204
  and POST bodies; Cookie crumbs; every 4.2 and 4.3.1 refusal (CR, NUL and whitespace at a
  value's ends, empty and non-token names, Host twice, an empty :path, :scheme and
  :authority outside RFC 3986's syntax, userinfo with https, an asterisk :path without
  OPTIONS, a Content-Length twice or past 64 bits), an http(s) request without an
  authority among them, and the accepted side of each (TE's trailers in any case, OPTIONS
  *, an IP literal, a scheme's digits and "+-.", userinfo with another scheme, a
  CONNECT), a percent-encoding cut by an exact-size authority's end, and Host standing for
  :authority; request trailers kept,
  refused (4.2, 4.3), past the limit and with the heap refusing each take; frame order on
  request and control streams; stream types; critical streams closed; QPACK both ways with
  a blocked section, its limit, bad instructions, Insert Count Increment and Stream
  Cancellation; 413, 431, GOAWAY and abandon; the heap refusing each take in turn; ten
  requests over a lossy, reordering link at three seeds; `config::valid` and the
  constructor's panic.
- `http3_streams_test` (the survey's rows,
  `research/protocols/compliance/surveys/rfc9114.md`, and Host against :authority after
  RFC 3986 6.2's normalization, http2_edges_test's table): SETTINGS, GOAWAY, MAX_PUSH_ID
  and a stream type read an octet at a time; 2000 unknown SETTINGS pairs; one-integer
  frames with no payload; streams ended, reset or refused before or at their type, and
  request streams reset, each more often than the stream limit, their credit given back;
  the QPACK streams reset; MAX_PUSH_ID on a request stream; zero-length DATA; trailers
  straight after the head and an empty trailer section; DATA short of the Content-Length
  before trailers; a Content-Length in the trailers; two Content-Lengths with one value,
  and two values with a body matching either; a blocked head with DATA and the stream's
  end behind it; one insert unblocking three streams; no Section Acknowledgment for a
  cancelled section; a second shutdown; a response section at and one past the peer's
  SETTINGS_MAX_FIELD_SECTION_SIZE; a decoder stream given no credit, Stream Cancellations
  piling up until H3_EXCESSIVE_LOAD (and its twin read, never closed); no insert while the
  encoder stream lacks credit, one again once it is read; a 100-continue expectation
  answered 100 before the body (none without one, none when the body is already there); a
  request the peer stopped while its trailers waited on QPACK never offered (its twin
  without the stop offered); `answers_acknowledged` false before a GOAWAY, and true under
  loss only once every response, control and encoder octet is acknowledged, in runs where
  an insert's packet was lost while every response arrived.
- `http3_blocked_test`: a request answered before its end was read (413) cancels its
  stream on the decoder stream, one read whole does not; a blocked head refused its decode
  scratch at each take in turn answered without keeping its blocked slot (a second blocked
  stream at SETTINGS_QPACK_BLOCKED_STREAMS 1 served, the connection open); a blocked
  section's inserts delivered an octet at a time take no more of the heap than a twin with
  nothing blocked; a request whose trailers wait on QPACK, stopped by the peer, reset by
  the peer while its caller holds it, or reset by its caller, cancelled at once and once;
  a body kept behind a blocked head, or offered with its head, refused each take in turn:
  whole or its request alone rejected, never shorter in silence.
- `http3_steps_test`: a response in steps, lowercased, its declared length and a caller's
  never, HEAD, steps out of order, the heap refused, back-pressure, claimed requests and
  release; trailers after the DATA, none, after a response without content, and refused
  by the heap; a status outside 200 to 599 (199, 100, 103, 600, 1200) panics in `respond`
  and `respond_head`, 200 and 599 answer.
- `http3_pulled_test`: a request offered at its head, its body read in pieces with credit
  following the reads, a read past frame octets, the framing the head says, trailers
  (blocked on the encoder stream, past the limit, and cancelled when the request is
  answered while they wait), a Content-Length broken, the rest refused after an early
  answer, a reset, `gather`.

## The server, over the simulator's datagrams with QUIC's test handshake

- `http3_server_test`: each handler kind, fields, a HEAD and a 304 whose buffered
  handler wrote a body answered with their heads alone, a serve's watch called after each
  turn,
  request trailers to a buffered and a streaming handler, a streaming response's trailers
  (past the inline ones; dropped without content), a streaming handler given the QUIC
  connection's peer (`http::peer_streaming_handler`), a streaming status outside 200 to
  599 answered 500 (written first or not), a throw before and after the head,
  503 on no response buffer (buffered and awaited) and on a refused task frame, a 431
  counted in `protocol_answers`, a pulled body past the stream's credit, a stalled reader
  holding the client back, 413 and 408 on a pulled body, an early answer's STOP_SENDING, a
  mixed handler's gathered and pulled bodies and a gathered 413, back-pressure and its
  timeout, a peer's reset, stop, a lossy link at three seeds.
- `http3_for_one_test`: a handler with `for_one`, awaited, streaming and buffered:
  requests open at once have an object each and every call about one comes to its own;
  each block of memory refused in turn, alone, in pairs and in eights, costs one request
  and leaves no object; an object that cannot be made is a 500, more often than there are
  streams; an object stays until QUIC has the last octet, and until its handler has
  returned when the connection ends first; the end stops streams at once and the others at
  the cut; the refusals in the handler's words, never as a success; a handler that streams
  some requests and pulls no bodies gets the others' whole, on an object made for the
  call.
- `http3_refused_frame_test`: with every coroutine's memory refused for a millisecond, in
  which the server has a turn, sends and waits, it asks for none; and with each request
  refused in turn, alone and with all later ones, the server, its connection and the
  handler that runs go on, and the client gets its answer.
- `http3_server_bounds_test`: a 503 at a request's start (its run record, response buffer
  or task frame refused; buffered and awaited) that the heap refuses to send, each take
  refused in turn, releasing the request: the heap back where it was after the stream's
  end. The stall deadline: a client that reads nothing has its response reset at the
  deadline, not before it and not at a later event (queued after the handler ended, and
  with the handler still writing, which is stopped), the connection serving on; a client
  that takes half its window each second against a two-second deadline gets the whole
  response, and with no deadline a ten-second stall is never cut; `valid` refuses a
  negative one. A response past one window but within QUIC's window and ring, its client
  reading nothing, lies all in QUIC's stream buffer, none queued in the server, and is
  reset at the deadline too, its record (kept for the acknowledgment) released, and a
  read twin served whole after it. The idle deadline: requests every 1.5 s against two
  seconds keep the connection; after the last, PINGs every half second do not: its
  GOAWAY (naming stream 12) at the deadline and not before, its close (H3_NO_ERROR) one
  deadline later, and the same for a client that sends nothing at all (the server's timer
alone wakes it), the twin with no deadline open after ten seconds; a request whose body
  never ends keeps it; a download read at half a window a second against a one-second
  deadline, its last ring in QUIC for two seconds, read whole with and without a stall
  deadline, then closed as idle; `valid` refuses a negative one, and it is off by
  default. The connections per address, over three QUIC slots: a second from the
  same address (another port) closed at its handshake with H3_EXCESSIVE_LOAD and counted,
  another address served beside it, the address served again once its first has gone,
  also while the ended connection's handler still runs (its state held); a client whose
  handshake never completed (its Initial, then silence) not counted. The stall case
  measures the heap after a first exchange and finds it there again after the reset. A
  request takes as many turns with two quiet connections beside its own as alone, for a
  buffered, an awaited and a streaming handler.
- `http3_server_sessions_test`: a stall deadline gives turns to its own connection and to
  no other, and each of several connections has its own deadline, whichever comes first. A
  connection made anew for another client ends the first one's state, with a handler that
  still runs and without one; no connection has a user after the server's end. The count
  of each address is compared with a plain table over random opens and closes, and a
  connection whose address's count finds no memory is refused.
- `http3_server_many_test`: the processor's own count of instructions for a request with
  1,000 connections is at most 3,000 above that with 10 (skipped where a program may not
  count). A client gets the slot of one that closed while the first one's handler still
  runs, with and without a turn between, and is served. The server ends with 1,000
  connections open and a request on each.
- `http3_server_alone_test`: one connection, its client quiet, no timer near. A handler
  rests a second, acts, and the client sees the act within 20 ms (its way is 5): buffered
  answers, a 204, an invalid status, too many fields, a throw; a streamed answer's end by
  `finish`, by returning, with trailers, cut short, aborted or thrown out of; a head, a
  piece, a refusal and each end while the handler rests ten seconds more; credit for an
  upload of five windows, read a piece a second; a 408 and a 413; and a stop.
- `http3_server_cut_test`: an upload of 100 bytes whose end never comes, cut by the
  server's end or by `read_timeout`. A streaming and a pulling handler that say nothing
  afterwards are answered 503, whatever they wrote, set or added before; behind the head
  the stream is reset; text, a 204, a trailer and a `finish()` after the cut go out as
  they are, but a `finish()` without a word behind the time's end is a 408 and says false;
  an upload that arrived whole still has its empty 200 (6 cases).
- `http3_server_stop_test`: serve's stop (RFC 9114 5.2). The GOAWAY at once, naming stream
  4 after one request; that request's handler not stopped (its whole second) and answered,
  serve returning when the client closes, not at `drain_timeout`; a request opened after
  the GOAWAY reset with H3_REQUEST_REJECTED, never given to the handler; a connection kept
  open after its last answer closed with H3_NO_ERROR once its client has acknowledged the
  GOAWAY (which it received first), within 200 ms of the stop (a round trip, the ACK delay
  and a closing period), not at `drain_timeout`; under 10% loss both ways (four seeds) a
  streamed 64 KiB response received whole before that close; the same response to a client
  whose application reads at most a stream window every 150 ms over a 40 ms round trip,
  behind its QUIC stack (a close at the acknowledgment would reach it before its next
  read), and stops reading at the CONNECTION_CLOSE, read whole: the close waits a closing
  period after the last acknowledgment; a connection its client keeps open with a request
  unanswered closed at `drain_timeout` with H3_NO_ERROR (a request whose stream the client
  never ends, and an hour's handler running, which is stopped), counted, also when an
  earlier stall deadline took the server's timer, and at once with a deadline of zero; a
  second client's handshake, begun before the stop, closed with H3_NO_ERROR when it ends,
  never served;
  serve returning at once with no connection open (stopped before its first turn, and
  after the last connection's end); a second serve serving until its own stop; `valid`
  refusing a negative `drain_timeout`; the drain's deadline kept when the timer fires for
  a stall deadline that is gone, with a silent client; a close after the last
  acknowledgment that comes before a later idle deadline; and serve returning in the
  moment of the last connection's close, which its client hears; a client refused after
  the stop, and served when the server serves again. A server without clients that gets a
  datagram of garbage, or refuses a client, serves on and answers the next one. Over a
  socket with several sends on their way, one that is stuck for 3 s and whose client's
  slot has had another since: the stop ends with that send.
- `http3_cut_test`: the cut at, before and after the stop, and again with the next serve.
  A send that the socket never ends, begun before the stop, at it, before the end or at
  it, holds neither the cut nor `drain_timeout` longer than `last_words`, to the
  nanosecond; a cut after `drain_timeout` gives no more time.
  The end holds though a client comes each second from the stop on and in the moment of
  the cut (all refused), though one acknowledged a packet 24 s late before the stop, which
  makes its closing period over 20 s (closed by the cut, or by itself before), and though
  the socket has no room for the last datagram: three times, then it goes; for ever, and
  the server ends `last_words` after the cut.
- `http3_refused_head_test`: a head that is too large for the client, has too many fields
  or has no valid status (one that finds no memory is `http3_server_bounds_test`'s), each
  with and without `stall_timeout`: the handler reads its request until it returns, then
  the client has its 503 or 500; the client's reset reaches the handler's stop; `abort()`
  is a reset; with an unread body the client gets its stream back. Under AddressSanitizer
  a freed request is seen.
- `http3_unread_body_test`: a handler that never reads its body (1 octet, one that arrives
  whole, a full window, three windows) and answers 403, aborts or throws, at once or
  later, or whose client cancels: 20 requests of a client that may have eight streams all
  end, and QUIC holds none of them. A client with more to send is told at once to stop.
  Over a line that loses a fifth of its packets too: there the STOP_SENDING is lost, or
  finds a client that has nothing more to send.
- `http3_flush_lost_test`: a body of a wrong length ends the stream before and during a
  write and a flush: none says true, the client hears of it at once; a flush behind
  `finish()`, with and without trailers, waits for the end.
- `http3_rounds_test`: eight streams that write a little each round fill their datagrams,
  each of which goes as soon as it is full; a piece goes at once, in one turn, when no
  task is ready, and after the first round that brings nothing though somebody is ready;
  one who writes an octet each round holds another's bytes for 16 rounds; a `write` or a
  flush takes the others' bytes along in the next turn; a head waits with the piece behind
  it; full datagrams don't wait, and the end of QUIC's buffer waits for the rest of a long
  response; at the stop nothing waits. And 40 random worlds, half of them over a line that
  loses packets, with every level mixed: every octet arrives, and once the handlers rest
  nothing is held back. The seeds 1 to 6,000 passed once over each kind of socket.
- `http3_server_scenario.hpp`: the bench the server tests share (the simulator's network,
  a server with its QUIC slots, the test client, metered heaps).

## Fuzzing, the examples, freestanding

- `http3_frame_fuzz`: the frame reader, chunked reading equal to whole reading.
- `http3_server_fuzz`, 6 seeds: a client's streams into the server connection over quic's
  harness, answered whole, in steps with trailers, reset or held.
- The usage guide's examples, each compared with its `.out` file: `http3_first_runs` (the
  server on io_uring with TLS 1.3, asked by curl 8.24 over HTTP/3: skipped without that
  curl or openssl), `http3_test_runs` (the handler over simulated datagrams that lose and
  reorder) and `http3_connection_runs` (`server_connection` from a loop of one's own, a
  response in steps with its queue bounded). `http3_connection` is also the footprint
  gate's program (`http3_footprint`).
- `vtr_freestanding_probe` (`tests/freestanding/http3_probe.cpp`): the server template
  with a pulling and a streaming handler, built on every freestanding preset
  (qemu-cortex-m and qemu-riscv32 among them).

## Mutations

`tests/mutations.json`. Eleven entries survive by design, each with its reason in its
`why`: most are second guards behind one that has its test, two cost only time, and three
need an order of events that no case stages.
