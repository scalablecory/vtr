# http2's tests

What each test checks; the README's Verification is the summary.

## Unit and twin tests

- `http2_hpack_test`: RFC 7541 Appendix C.1 to C.6, each example decoded and encoded byte
  for byte (the integers and Huffman alone are `field_coding_test`'s); a static lookup
  against a walk over the table, for every name, near name and value; table eviction,
  compaction and the self-evicting name of 4.4; a growing table's storage taken as entries
  need it, bounded by its size, given back, and refused; an entry that does not fit the
  decode buffer inserted from a heap block, and that block refused; an entry without name
  and value, in a table that holds no octets, read and named (linux-asan); size update
  rules; an HPACK bomb counted, not stored; the hpack-test-case corpus (decision 0048:
  stories 00 to 03 of each encoder vendored in `hpack-test-case`, MIT; the whole corpus
  when installed under the user's `.local/opt/hpack-test-case`), each story decoded,
  re-encoded by ours and decoded again.
- `http2_connection_test`: 45 frame-error cases, each checked as a connection error
  (GOAWAY with its code) or a stream error (RST_STREAM, no GOAWAY); SETTINGS taking effect
  on acknowledgement, a raised stream window from when it was sent (its twin unsent
  refusing the same DATA); windows at 2^31-1 and one past, negative windows after a
  SETTINGS change; CONTINUATION in and out; the abuse limits (resets the peer's frames
  make a server send spending the reset budget its own resets spend, CVE-2025-8671, beside
  streams answered, refused and a client's resets that spend none); GOAWAY in both roles
  (a server's graceful one in two steps, the final at its PING's ACK and not at another,
  or at a second call; a client's one);
  48 malformed requests (`:path` "*" without OPTIONS, userinfo in `:authority`, empty and
  colon names, CR, NUL and surrounding whitespace in values, controls, SP and high octets
  in pseudo fields, differing Content-Length, a `:scheme` or `:authority` outside RFC
  3986's syntax, a TE other than "trailers") with their accepted twins (TE's "trailers" in
  any case, a scheme with each character a scheme may have, an IP literal and every
  sub-delim in an authority), a percent cut off by an authority's end, a trailer with a
  CR, and 11 response cases; RFC 9218 ordering; `config::valid` and a connection built
  with an invalid config. `http2_priority_test`, `http2_prepared_test` and the
  compile-fail `http2_prepared_refused_*`.
- `http2_edges_test` (20 cases): a new stream left unread while its caller holds it; Host
  against :authority after RFC 3986 6.2's normalization (case, percent-encoding, default
  and zero-led ports, IP literals, userinfo) and an http or https `:path` that is not
  path-absolute, in 22 rows of accepted and refused requests; survey rows other suites
  test: HEADERS too short for its pad length or priority fields, an unknown frame inside a
  field block, a zero-length Huffman value, a RST_STREAM never answered with one; in the
  client role a server's SETTINGS_ENABLE_PUSH of 1, a response over CONTINUATION frames,
  HEADERS after a response ended, DATA after a 1xx, frames read after the client's GOAWAY,
  and a client out of stream IDs (started at 2^31-3 by the test's
  `connection_test_access`). The owed answers: `receive()` stopping before the frame past
  each bound, once, and a caller that never writes ended when the reset ring holds only
  owed resets. Resets remembered: DATA in flight on 40 streams reset at once ignored, and
  a reset remembered for the ring's size of later resets and no more. The decoder's table:
  a peer filling a `header_table_size` of 8192 decoded, a refused growth a
  COMPRESSION_ERROR, a peer filling the initial 4096 octets before it acknowledged our
  smaller `header_table_size` decoded; a view with too few resets refused.
- `http2_places_test` (5 cases): the places for streams that a connection looks at. The
  core: marks written into the places behind the one in use are neither read nor changed
  by a request, SETTINGS both ways, a window update and a GOAWAY; after all eight were
  full, and with an empty place used again before seven others, one stream has one place.
  The server: its slots in use, one after another, four at once, and behind empty ones.
- `http2_places_random_test` (5 cases): the same against the plain way. The table that
  finds a stream by its ID against a look at each slot, with IDs that share an entry of it
  (300 seeds), and storage for more streams than it can count. Of connections each seed's
  steps are taken twice, by a connection as it is and by one made to look at every place
  before each step; places, frames, answers and times must be equal, and nothing may stand
  behind the places in use. The core as server and as client, 1,500 seeds; a server whose
  handlers run on after a reset, and one whose handlers run on after their answer, 200
  seeds each.
- `http2_next_stream_test` (1 case): `next_stream()` names the stream that a look at all
  of them finds, after each step of 1,500 seeds: up to 24 streams with priorities that
  change, windows that open, shut and go below zero, the connection's window used up in
  half of the runs, ends without bytes, resets. It counts how often both kinds of one
  urgency could go, eight streams at once, and an end while others wait for the
  connection's window.
- `http2_heads_test`: a listed `http::prepared_head` goes as its HPACK image, an unlisted
  one field by field (an unlisted head beside a listed one keeps its own fields), and both
  decode to the fields the run-time head has, in order; without an encoder table the image
  is the run-time block byte for byte.
- `http2_adapter_test` (the simulated twin): server and client over simulated streams,
  with chunked delivery, partial writes and three seeds; concurrent streams, bodies past
  the windows, 413, 431, 500, 503, refused streams retried, graceful stop, idle timeout,
  an HTTP/1.1 request answered with GOAWAY(PROTOCOL_ERROR); the server and client configs'
  `valid()` and their refusals (the accept loop, a connection, `exchange`); the arenas
  (pages taken and given back, taken past the connection, a memory refusing everything,
  refusing at each allocation site of a request (503) and of a response, a handler that
  frees the arena it took: a HEAD answered without content, in a forked child; a throw
  giving `on_failure` an empty head; a pulling handler's trailers after an early take),
  with request and response trailers sent by a peer driven frame by frame; a connection
  whose task's frame is refused closed and counted, the next one served. Bursts in one
  write past the owed-answer bounds to a peer that reads: five PINGs, 21 uploads of which
  17 are refused, 200 PINGs with 100 uploads, each answered and the connection kept; and a
  server's 50 PINGs and 12 SETTINGS to the client, each acknowledged.
- `http2_awaited_test`: the awaited kind (handlers running at once, capped at the
  streams setting, past `read_timeout`, stopped by a reset, a close and the server's
  stop, a reset stream's slot refusing the next), both kinds' failure boundary, and
  a handler's `always_fields` on handler, error and limit answers.
- `http2_streaming_test`: pulled bodies, the client driven frame by frame: a body many
  times the connection buffer through the streaming and the pulling kinds, the mixed kind
  (a claimed request streamed beside a buffered or pulled one; its stop at a reset and at
  the peer's close), a slow reader's window held closed while other streams on the
  connection complete (their completion order pinned), two unread bodies holding at most
  their windows' buffers each with a `max_request_buffers` of 1 refusing neither, 96 431s
  to requests still arriving after heads that nearly filled the output each answered (none
  reset), 413 mid-body, a reset and a close mid-body, 408, DATA parked before our SETTINGS
  were acknowledged (stored once the reader takes room, or its stream reset; another
  stream's response written during the park flushed then), a response longer than a
  response buffer, a streamed response's trailers (six, after a 40,000-byte body finished
  at once or flushed in pieces, or after no body; dropped for HEAD; a section over
  `response_room` resetting the stream; a CR LF and a `content-length` refused), a throw
  before and after the head, `failure_response` answering a throw before the head (its
  HPACK set, a HEAD's length, after a failed body, the buffer of the unsent piece, none
  free: a bare 500; not after the head or an `abort()`), and a handler that took the arena
  into a local and freed it (a HEAD's writes dropped; a throw, after a take at once or at
  the body's end, giving `on_failure` an empty head); a streamed response with more added
  fields than `inline_fields`; the whole-request deadline (`request_timeout`): a body
  trickled in before each `read_timeout` answered 408 at it for the buffered, streaming
  and mixed kinds beside streams answered as usual, none when unset, a deadline left by an
  ended request not ending the connection, and a negative one refused.
- `http2_ending_test` (7 cases): `run(ending, stop)`: an awaited request answered in full
  after `ending` while one on its way is refused, both GOAWAYs' last numbers; stopped at
  `stop` and its answer sent; an event stream stopped at `ending` beside it, and a handler
  that writes without a pause; a body still arriving at `ending` served, one complete
  after `stop` begun with its stop requested; a parked pulled body arriving whole; a
  buffered handler.
- `http2_cut_test` (9 cases, each way of serving with one signal and with two):
  `server_config::cut` in the moment in which a stopped server waits for a send, a window,
  a handler, a request's body or its client's last words; alone, before the stop.
- `http2_room_test` (9 cases): a client within its limit on streams, whose slots are held
  by handlers of streams that it took back, that were answered in full, or whose response
  was given up: answered when the handlers end within 100 ms, else refused, after one such
  wait and until there is room; after the server's stop refused at once. A head whose rest
  came while the server did something else for longer than `head_timeout`.
- `http2_rooms_test` (10 cases): the rooms of a response (decision 0294). http's shared
  suite (`vtr/http/testing/rooms.hpp`, asked through `tests/rooms_over.hpp`) over
  simulated streams and over the native TCP stack; there a flush whose bytes TCP keeps for
  its turn's end, which sends them before it returns; then what frames show: what a client
  that reads nothing holds and for how long, writers in line, a request taken back, a
  buffer and a frame refused, trailers, and a refused status.
- `http2_rooms_linux_test` (1 case): the same suite over io_uring's sockets.
- `http2_rooms_ends_test` (36 cases): how a response with rooms gets its last bytes out.
  30 cases are http's suite (`vtr/http/testing/room_ends.hpp`): when each level goes, a
  flush after a window that cut a slice, two at once; a stop, a slow client, one that
  leaves or breaks off, all while the handler writes or after it has returned; HEAD and
  204, a page without an end among them; a throw or a refusal with a read or a wait under
  way; a block refused at any place; a mixed handler. Six are HTTP/2's own: `ending`,
  `stop`, a last buffer taken slowly or never, a reset, and a handler with an object for
  each request.
- `http2_rooms_random_test` (2 cases, 1,500 seeds each: a response with rooms, and one of
  text alone): one to three streams, each with one to three writers with slices, text,
  flushes and pauses, windows down to a byte, request bodies, trailers and declared
  lengths, a stop at any time, a client that leaves, a connection that breaks, over a
  layer that holds what was written with `io::more`, takes half of it or fails
  (`tests/holding_stream.hpp`). Its first comment lists what it leaves out.
- `http2_last_words_test` (12 cases): a refusal's page, its end and its time after the
  stop; a handler's last word after the stop with every level and window; a stop in the
  middle of a write; a writer without an end, of text and in rooms; a head that goes after
  the stop; a client that opens no window, with the limits as they come; a writer that
  stands in line for longer than `write_timeout`; one who comes before the writer in front
  of it is awake (its turn); what a response that has gone gives back; what a stream that
  is alone costs.
- `http2_late_status_test` (8 cases, for text, text beside rooms, and slices): a status
  that gets or loses its body after a write, with a pause, a return and a flush behind it,
  under HEAD, with a writer in line, and behind the head; a write of nothing that sends
  the head; each frame that a handler's response asks for refused in turn.
- `http2_flushed_test` (12 cases): flushed bytes arrive though those behind them are given
  up in the middle of a write; over a layer that keeps what an `io::write` gave it, a
  flush that says true has sent all, with no write more than it needs: with nothing left
  to send, behind another flush, beside one under way, and when the write fails; text and
  slices with a level of their own; a handler whose `body.read()` the stop ends and that
  answers, says nothing, has written a part (an echo in text, in slices, in both), calls
  `finish()`, or sets a status or a trailer; a whole answer whose request's body is unread
  at the stop. Text, rooms and a pulling handler.
- `http2_lost_test` (2 cases): a body of a wrong length, or one that is malformed
  otherwise, ends the stream before and during a write and a flush, and none says true;
  behind a DATA frame that a send's time-out cut the client gets not one octet more.
- `http2_unread_body_test` (2 cases): a handler that never reads its body (1 octet to
  100,000) and answers, aborts or throws, at once or later, or whose client sends a
  RST_STREAM: 120 requests on one connection end, and then 200,000 octets still arrive.
- `http2_held_test` (24 cases): text written with `io::more` leaves when its handler
  waits; one frame and a length for a handler that doesn't wait; a write with `io::write`
  or `io::flush`; trailers; a graceful stop and a last word; HEAD, 204 and 304 of a page
  without an end; a refused head; a write after `finish()`; a throw before and after the
  head; two writers, and one that is destroyed in line, in each place; 100 streams at
  once; handlers that are ready again at once, and what does not wait for them (an end, a
  PING's answer, a flush and a slice with a level, also during a write); a connection that
  breaks in such a round, and two connections on one executor; which
  level the connection's own writes have, and that none is left owing.
- `http2_rooms_refused_*` (compile only): the forms in which a handler takes rooms, or
  none, and the message for each that asks in a way the server can't see.
- `http2_for_one_test` (8 cases): a handler with `for_one`: requests open at once
  (awaited, with a body, streamed; buffered) each served by their own object; a failure
  told to it and answered by it; when it goes: after an answer, a reset (not before a
  handler that hears no stop has returned) and the connection's end; its place used again
  over 150 requests; none for a head that is refused; a constructor that throws, 110
  times beside a request that goes on.
- `http2_refusal_test` (5 cases): a handler that writes the body of refusals
  (`refusal_response`), with an object for each request and without: 413, 431 and 500; a
  status that it changes; HEAD, and a head too long to know the method; no buffer, 120
  times.
- `http2_refused_frame_test` (6 cases): each frame that a connection asks for after its
  own refused in turn, also the goodbye's: its handler is stopped and awaited, the client
  hears of it before that, one count for one connection; a streamed response whose end
  gets no frame.
- `http2_window_test` (12 cases): a PING answer written before the DATA its window update
  lets out (RFC 9113 6.7); the window deadline (`window_timeout`), the client driven
  by hand: a response whose stream window stays closed reset (CANCEL) at the deadline
  while other requests on the connection are answered, two held from different times
  each reset at its own, one held by the connection's window, six on every response
  buffer for three rounds, a response whose window reopens before each deadline sent
  whole past five deadlines in all, none reset when unset, a streaming handler's write
  refused and its task ended (counted once while it lingers past another stream's
  deadline), and a negative one refused; and the handler's `window_waiting`, told once
  when a response starts to wait for the stream's window (its credit, bytes held and the
  deadline it is reset at, nothing for a response the window takes at once) and for the
  connection's; and its `window_waited`, told once a wait as the response's DATA goes
  again after each reopening, none for a response reset while it waits.
- `http2_altsvc_test` (7 cases): the ALTSVC frame of a handler naming alternative
  services (RFC 7838 4): one per connection on stream 0 before the response's HEADERS,
  the origin lower case without port 443 (another port and an IPv6 literal kept), an
  authority it cannot name skipped for the next request's, the authority length at its
  limit and one past, an empty value or no `alt_svc()` sending none, the peer's frame size
  at its limit and one past, an output buffer one octet short.
- `http2_told_test` (3 cases): a handler's `stream_started` before each call, and its
  `response_written` per stream only after the write that carried its END_STREAM, the
  small response told before the large one's last frame; twenty streams ended before one
  flush each told once after it (the held table grown past its first eight), and with the
  connection's memory refusing that growth, the twelve that found no room told at once and
  the eight held after the flush.
- `http2_pieces_test`: frames longer than a full input (`receive`'s `in_full`), each type
  taken in pieces with a whole frame's checks.
- `http2_pool_test`: connection buffers smaller than a frame; what an idle and a busy
  connection hold; a dry pool answered at once: a connection closed (its half pair given
  back), a request's missing output buffer closing its connection, its body refused with
  REFUSED_STREAM, a streamed write's missing response buffer answered 503 before its head
  and reset after it (three rounds each, the reset while the handler still runs), each
  within 100 ms of virtual time, and the next one served once buffers are back.
  `http2_streaming_test` has the pulled body's 503.
- `http2_bodies_test` (8 cases): a 60 KiB body to a buffered and to an awaited handler
  (gathered past its buffer), a 100 KiB buffered response and its HEAD, twenty added
  fields in one HEADERS and more than the server's own field table holds, a gathered
  body's memory refused (503), and a body over `max_body` (413).

## Interop

- `http2_interop`: h2spec 2.6.0 (pinned by SHA-256, decision 0048) against `http2_hello`
  (`http2_hello_server.cpp`) on io_uring sockets, 146 tests, 146 passed; curl 8.5.0 with
  nghttp2 1.59.0 (`--http2-prior-knowledge`: GET, a body, three requests on one
  connection, a 413). Each tool that is not installed is skipped, never passed.
  `http2_stream_interop` runs the same against `http2_stream_hello`
  (`http2_stream_hello_server.cpp`), a streaming handler reading each body as its DATA
  arrives, so h2spec's flow-control cases meet windows reopened only as it reads.
  `interop_test.py` drives both.

## The guide's examples

- `http2_first_runs`: the weather station of `examples/http2_first.cpp` served over both
  versions, asked by curl (`examples/http2_first.py`): the reading, a log by each version
  byte for byte, a long log and the reading at once on one connection (the reading ends
  first), 404, 405 with `allow`, and HTTP/1.1 at the HTTP/2 port.
- `http2_rooms_runs`: the three pages of `examples/http2_rooms.cpp`, asked by curl
  (`examples/http2_rooms.py`): two halves out of order, 10,000 lines, a file read in three
  parts at once, alone and eight times on one connection, and the answer to HTTP/1.1.
- `http2_test_runs`: the station's handler asked by this library's client over simulated
  streams (`examples/http2_test.cpp`): four requests in one exchange, a body cut at its
  storage, and a request after the server's GOAWAY reported `refused`.

## Fuzzing and mutations

- Fuzz targets `http2_connection_fuzz` (either role, with an adapter's actions between
  pieces) and `http2_hpack_fuzz` (blocks sharing a table, round trip through the encoder).
- Mutations (`tools/mutate.py --spec tests/mutations.json`, each killed): the awaited
  kind's wake, stop, drop and refusal, the failure boundary, `always_fields`; a request's
  fields and trailers reaching the handler, each arena check (a refusal of the memory at
  each site of a request, a full client arena at each site of a response, given back once
  the HEADERS are written), the configs' `valid()` and where each is refused, the
  rapid-reset budget, the CONTINUATION bound, the block storage bound, block contiguity,
  the connection and stream window overflow checks, the stream receive window, the
  SETTINGS flood bound, DATA padding at its boundary, the SETTINGS_MAX_FRAME_SIZE range,
  streams above our GOAWAY, a later GOAWAY's last stream, the RFC 9218 alternation,
  STREAM_CLOSED after a reset, whitespace in values we send, size updates over the
  setting, eviction, `max_request_buffers`, and 413.
