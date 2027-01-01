# 0117: Server-sent events in web: a streamed route, its framing, and its cancellation

- Status: auto-accepted (implemented 2026-12-17, before the owner could accept it)
- Date: 2026-12-17
- Phase: 12g
- Governs: `examples/hello-web/`, `examples/collector/`, `libraries/net/http/`,
  `libraries/net/http2/`, `libraries/net/http3/`, `libraries/net/netstack/`,
  `libraries/net/netstack/tests/`, `libraries/net/tcp/`, `libraries/net/web/`,
  `platforms/web-host/`

## Context

hello-web's live log (decision 0116 item 9) needs a route that answers with an event
stream (`text/event-stream`, WHATWG HTML 9.2) and keeps writing as records arrive. `web`'s
routes are awaited handlers: the router (`web::router`) is the server's one handler, and
`http` and `http2` buffer an awaited handler's whole response until its await ends
(`web`'s README, "Not supported": a coroutine handler that streams its response). Both
servers already have a third kind, the streaming handler (`task<void> stream(const
request_head&, body_reader&, response_stream&)`), whose writes await the transport
(back-pressure), chunked on HTTP/1.1 without a declared length and DATA frames on HTTP/2;
but a server picks one kind per handler type at compile time, so a router cannot be
awaited for most routes and streaming for one.

The owner's directions bind the shape: bodies stream with flow control as back-pressure,
and whole-body buffering only when the handler asks; strict pay-for-use (a table with no
event route has none of this); no buffer a reader can make the writer wait on without
bound.

## Alternatives

- **A response that can flush mid-await.** `http::response` gains a flush hook (a
  function and its context) the awaited path sets, so a route writes, flushes, writes.
  Every server's response grows by the hook and both servers' awaited paths gain a
  second sending mode; the hook is there in every program, with or without an event
  route. Refused: not pay-for-use, and a second streaming path beside the one that
  exists.
- **The host splits the handler.** The host serves a streaming wrapper that sends event
  routes to their writer and everything else through a buffered adapter over the router.
  The adapter re-implements what the servers do for a buffered request (the body into
  the buffer, the response's framing, Date, the error page) for every request, event
  route or not. Refused: a second request path to test and keep equal to the servers'.
- **A handler that picks its kind per request (chosen).** A handler that is awaited and
  also has `stream()` and `streams(head)` is asked after the head; the server takes the
  existing streaming path for a request it claims and the awaited path otherwise. Both
  paths exist already; only a handler that has `streams` instantiates the choice.

## Decision

- **1. The per-request kind, in `http` and `http2`.** A handler with an awaited call
  operator, a `stream(head, body, out)` member as the streaming kind's, and
  `bool streams(const request_head&) const noexcept` is a mixed handler (a concept in
  `<vtr/http/server.hpp>`, which `http2` reuses). After the head is parsed the
  connection calls `streams(head)`: true takes the streaming kind's path for that request
  (`stream_request` in `http`, the stream task in `http2`), false the awaited (or
  pulling) path, as today. A handler without `streams` is served as it is now: no
  branch, no second path compiled.
- **2. The route.** `web::events<"/log", fn>` (a route kind, in a header of its own in
  `web`) takes a GET whose handler is `vtr::task<void> fn(web::event_writer&, args...)`,
  with the same bound arguments as other routes (state, the host view, captures). A
  router whose table holds one or more `events` routes has `streams(head)` (true for a
  request that matches an events route's method and path, and for nothing else) and
  `stream()`, which runs the matched route; a table without one has neither, so its
  servers compile as today. The router's refusals (404, 405, 406) stay on the awaited
  path.
  As built: an events route is `route<"GET", Path, detail::event_route<fn>{}>`, so the
  table's trie matches its path and refuses other methods (405 with Allow) as for any
  route; its path is literal and it takes no predicates, so its handler's arguments after
  the writer are state objects bound by type (a capture has nothing to bind). streams()
  compares the target's path as written; an escaped spelling of it reaches the table's
  stand-in handler, a 404. A router with an events route is awaited even without a
  coroutine route (its operator() returns a ready awaited_response), since the mixed kind
  is an awaited one. (Amended by decision 0286 item 10: events routes gain captures and
  are matched as a GET route of the same pattern; filters, when they exist, run before
  the head so an events route can refuse with an ordinary response; the early head of
  item 3 stays for an accepted stream.)
- **3. The response.** `event_writer` sets 200 with `Content-Type: text/event-stream`
  and `Cache-Control: no-cache` and no length: chunked on HTTP/1.1, delimited by close on
  HTTP/1.0, DATA frames on HTTP/2. A HEAD to an events route gets the head alone.
- **4. Framing (WHATWG HTML 9.2.6, the event stream's interpretation).** The writer
  formats, never parses (`<vtr/web/event_format.hpp>`: `format_event`,
  `format_comment`, `format_retry`):
  - an event: an `event:` line when its name is not empty, an `id:` line when an id is
    given, then the data split at each LF, CR or CRLF into one `data:` line per line (an
    empty data is one `data:` line), then a blank line, which dispatches it. A name or id
    holding LF or CR, or an id holding NUL (the client ignores such an id), is refused
    (`invalid_argument`) before anything is written: a field cannot inject a line.
  - a comment: `:` and the text, one line per line, no dispatch (a keep-alive or a note
    the client ignores).
  - `retry:` and the milliseconds, the client's reconnection time.
  Each line ends with LF. The stream starts with no byte-order mark.
- **5. Back-pressure.** Each call formats into the response's buffer and is sent before
  the call's await ends (`write`, then `flush`): a writer that is not sent cannot go
  on, so the server never holds more than one response buffer for an event stream,
  whatever the reader's pace. A producer that must not wait (a logger) puts a bounded
  queue in front of the writer; that queue is the producer's, not `web`'s.
- **6. Cancellation.** `event_writer::stop()` is a cancel token that fires when the
  client goes: on HTTP/1.1 when the connection's peer closes or resets while the handler
  waits (the server's peer watch, as an awaited request without a body has it), on
  HTTP/2 at the stream's RST_STREAM or the connection's end, and when the server stops.
  A handler awaits its source with that token, so an idle stream ends when its client
  does, not at its next write; a write after the client went returns false and the
  handler returns. Returning ends the response (the last chunk, END_STREAM).
  As built: the token is `event_writer::stop()`, over the servers'
  `response_stream::stop()`; on HTTP/1.1 the watch runs for a mixed handler's streamed
  request without a body (`connection::start_watch`), as for an awaited one. (Amended by
  decision 0286 item 10: the route is selected by the matcher like a GET route with the
  same pattern, captures included; the watch and cancellation stay.)
- **7. No fuzz target.** The route reads no input beyond the request head, which the
  servers' parsers already fuzz; the writer only formats.

## Consequences

- An events route holds its connection (HTTP/1.1) or one stream (HTTP/2) for as long as
  the client listens: the connection limit counts it. A browser's EventSource
  reconnects on its own after an end; `retry` sets its delay.
- The mixed handler's connection coroutine has both paths: its frame is the larger of
  the two kinds' plus the choice, paid only by a table with an events route.
- A handler that throws after the head went out resets the stream, as any streaming
  handler's failure does (decision 0096 item 19); before, it is the bare 500 (no error
  page: `failure_response` is the buffered kinds').

## Amendments

- **A1. Item 5's bound holds at the TCP level, by the peer's window (2026-12-23).** Item 5
  held per send, not per stream: on the native stack an owned write (`write_owned`)
  completed as soon as the TCP send buffer had a free range (`tcp::send_buffer::max_ranges`,
  8) and kept its lease until the peer acknowledged it, so a reader whose receive window
  had closed let one stream queue eight unsent response buffers, the twin's whole response
  pool, and other connections got 503 "no response buffer". With the window still open, an
  event stream's flushes (a line each, far smaller than a segment) were all in flight and
  each held its buffer until its ACK: in the twin, six log lines in quick succession
  emptied the response pool and the stream's next write failed, ending it. Now every owned
  write of `net::tcp_stream` is admitted by `tcp::connection::owned_room()`: one of at
  most a segment that fits the send ring is copied into it and its buffer goes back at
  once (`copies_owned()`); a larger one is lent only when what waits unsent is less than a
  segment and part of the newest range (`lend_room()`), so the peer's window and ACKs pace
  it. A stream holds at most one response buffer unsent, plus the large writes the peer's
  window holds in flight (min(cwnd, rwnd, 8 ranges), released as they are acknowledged),
  whatever the reader's pace. The contract is tcp's, so it holds for every protocol on the
  native stack (HTTP/1.1, HTTP/2's connection, the events route), not only for http. No
  wait for a pool buffer is added (decision 0124): the write waits on the peer, as a full
  range list made it wait before. HTTPS copies each record into the TCP send ring
  (`tls_stream` writes borrowed leases), which bounds it already. A peer that stops
  acknowledging altogether keeps the large writes in flight until retransmission gives up
  (minutes) or the connection is ended; the http server's `write_timeout` ends a
  response's write first. On Linux the kernel's socket buffer paces the copy.

- **A2. Captures, and refusing before the head (decision 0286 item 10).** Item 2's
  literal-path rule is amended: an events route with a capture, such as
  `web::events<"/devices/{id}/feed", feed>`, takes the request the router's matcher
  selects for it, as a GET route with the same pattern does (escaped spellings, the
  capture's binding rules, the 405 and Allow choice), and the handler binds the capture
  as any handler does. Events routes can refuse a request as an ordinary response from a
  filter before the head is sent, once filters exist; item 3's early head stays for the
  accepted stream, because it is what makes a browser's `EventSource` open at once.
  Predicates and bodies on events routes stay unsupported. Item 6's watch covers a route
  so selected.
- **A3. An event goes with the others that are ready (decision 0293).** Item 5's "`write`,
  then `flush`" is amended: behind its event, and behind the head, the writer says
  `io::write`. The await still ends when the connection has the bytes, so item 5's bound
  holds; they leave when the handlers that are ready have had their turn. With a flush for
  each, one change that wakes 100 listeners cost a system call for each of them. A handler
  that computes for long behind an event has `event_writer::flush()`.

## Evidence

- WHATWG HTML Living Standard, 9.2 Server-sent events (9.2.5 parsing an event stream,
  9.2.6 interpreting it): the line rules item 4 states.
- `http::connection::stream_request` and `response_stream`
  (`libraries/net/http/include/vtr/http/detail/server_head.hpp`, `server_response.hpp`),
  `http2`'s `server_connection::response_stream`, and the kinds' selection in
  `server.hpp` of both, read 2026-12-17.
