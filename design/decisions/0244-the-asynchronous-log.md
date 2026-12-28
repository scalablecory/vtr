# 0244: The asynchronous log: operations as start, progress and end records, and run-time levels

- Status: proposed
- Date: 2026-12-24
- Phase: 12g (item (j), parts j1 and j2)
- Governs: `libraries/core/log/`, `libraries/media/text-grid/`, `libraries/media/canvas/`,
  `libraries/net/dhcp/`, `libraries/net/mdns/`, `libraries/net/ntp/`,
  `libraries/net/web/`, `libraries/net/netstack/`, `libraries/net/tcp/`,
  `libraries/net/http/`, `libraries/net/http2/`, `libraries/net/http3/`,
  `libraries/net/dns/`, `libraries/security/tls/`, `libraries/security/tls-stream/`,
  `platforms/web-host/`,
  `examples/hello-web/`, `showcases/hello-web.md`, `tools/test-runner/`,
  `tests/freestanding/log_probe.cpp`

## Context

The owner (2026-12-24) wants the showcase to make concurrency visible: "the current log
looks like things might be happening sequentially"; "a log line that evolves -- an async
i/o could indicate its current status, some graphical spinner could be shown while it's in
progress, the log line itself would support a 'started' and 'finished' time"; "cheap to
emit, give breadcrumbs for the UI"; "easy to turn off (like log level filters at runtime
*and* compiletime)".

Decision 0108 items 20 to 23 made each record a one-shot event: an instant, a level, a
category, a static message template and up to six typed fields, 192 bytes, put in a
per-core ring by the call site and formatted only by the sinks. Filtering is compile-time
only. Item 24 routes the protocol libraries' events through the host's seams (`Reports`,
`on_event`, observers), so no protocol library depends on `log`.

A renderer that draws an operation as a line that evolves (the display's waterfall, 12g
(j3); the browser's, (j4)) needs, for each operation: when it started and ended, what it
is, what it is doing now, what it is part of, and how it ended. Those must come out of the
same stream of records, at the cost of a record each, with nothing kept for open
operations anywhere but in the operation's own frame.

## Alternatives

- **Formatting at emit**: the call site renders a status text ("fetching upstream.test")
  into the record. Every emit then pays the formatting the sinks do today only once per
  sink, on the drain's core and not the caller's, and a structured sink loses the fields.
  Refused: it moves the cost to the hot path, which item 20 exists to avoid.
- **A span table in the drain**: the logger keeps a table of open operations (id, start,
  label, state), updated by the records, and renderers read the table. It bounds the
  operations open at once (a table full of slow lookups refuses new ones, or grows: every
  logger pays its size whether it traces or not), it must be shared by the drain and the
  call sites (atomics in the multicore form), and its state duplicates what the records
  already carry. Refused: the stream alone is enough when each record of an operation
  carries the operation's id, parent and start.
- **Breadcrumbs in the protocol libraries** (proposed by the worker; refused by the lead,
  2026-12-24): each library type that runs an operation (`ntp::full_client`,
  `dns::resolver`, the mDNS responder, the DHCP client, the TLS and HTTP connections)
  takes one more template parameter, a tracer (`log::off`, empty, or a pointer to a
  logger), and writes the breadcrumbs under its own category. It sees every step, but it
  gives each library a dependency on `log` and a template parameter, against item 24.
  Chosen instead: item 9 below.
- **A run-time level as a branch on a global**: one flag per category, a global variable.
  It costs every program a global and a load, also one that never changes a level, and
  two loggers of one program share it. Refused for a `Config` choice, item 6.

## Decision

- **1. Kinds**: a site (item 20's static call-site description) gains a kind: `event`
  (item 20's record, the default), `start`, `progress`, `done`, `failed`, `cancelled`,
  and `drops` (the drain's drop warning, item 21). The kind is static, in the site, so
  a record does not grow for it and a sink tells the kinds apart by one load.
- **2. Fields**: a record of an operation carries its id (32 bits, in the record's four
  bytes of padding: the record stays 192 bytes), its parent's id (0: none) and the
  instant it started, in the last of its six field slots. Every record of an operation
  carries all three, so a renderer that lost the `start` to a drop still draws the
  operation from its `end`: its bar from the start instant, under its parent. An
  operation's message therefore takes at most five fields (a compile error past that).
  The text and arguments are a site's and fields as today: a `start` is its label
  ("query {server}"), a `progress` its state ("request sent"), an end its result
  ("offset {ms} ms"). An end's elapsed time is its instant less the start, which the
  console prints and a renderer computes.
- **3. Ids**: a counter in the logger, 32 bits, 0 skipped; one per core, with the id
  `n * cores + core`, in the multicore form, so no atomic is needed in either form. Ids
  wrap after 2^32 operations (a core's in the multicore form): a renderer that keeps an
  operation open that long may see its id again.
- **4. The token**: `lg.start<C, "label {x}">(x)` returns an operation token, or
  `lg.start<C, "...">(parent.id(), x)` with a parent. The token is move-only, allocates
  nothing and lives where the caller keeps it (a coroutine frame, a connection's state).
  It holds the logger's address, its id, its parent and its start instant (24 bytes on
  both pointer widths). `op.progress<"state {s}">(s)` writes a `progress`;
  `op.done<"...">(...)` and `op.failed<"...">(...)` write the end and close it; a closed
  token ignores further calls. Its destructor writes `cancelled` when nothing ended it,
  so no line is left open by an exception or a cancelled coroutine. Moving a token moves
  the operation; assigning one ends the operation the target held as cancelled first.
- **5. Levels of an operation**: the start's level and category filter it (item 22's
  compile-time filter, then item 6's run-time one). Its `progress` and end records are
  written whenever the operation is open, whatever the level is by then, so an operation
  started while its category is on always ends. A `done` is at the start's level; a
  `failed` at warning or the start's level when higher; either may name another level
  (`op.done<level::notice, "404">()`), which colours it and does not filter it.
- **6. Run-time levels**: `Config::level_slots` (0 by default) gives the logger a table
  of that many minimum levels, one byte each, indexed by category id, set while it runs
  (`set_level(cat, level)`, `set_off(cat)`, `set_all(level)`). A call whose level and
  category the compile-time filter keeps then makes one compare against its category's
  byte; with 0 slots there is no table and no compare. A call site in a category whose
  id is not below `level_slots` does not compile. In the multicore form the bytes are
  relaxed atomics (a plain load on every target). A threshold set while records of the
  category are in the rings does not remove them.
- **7. Compiled out**: when the start's level or category is compiled out, the token is
  an empty type and every call on it is nothing: no clock read, no id, no copy, no field.
  An empty local that lives across a `co_await` may still take a byte of a coroutine
  frame; a host keeps its tokens as `[[no_unique_address]]` members of state that is in
  the frame already, so compiled out they take nothing (measured in the evidence).
  Turned off at run time, the token is inert: its logger pointer is null, and each call
  on it is one branch.
- **8. Drops**: an operation's records go through the ring as any record, and a full ring
  drops them as any (item 21). The drain's drop warning (kind `drops`, with its core)
  tells a renderer that any operation open on that core may have lost its records: it
  marks those lines unknown until another record of theirs arrives. A `start` that is
  dropped still opens its operation (the token holds the id), so its `progress` and end
  are written after the drop warning.
- **9. Where the breadcrumbs are made** (the lead, 2026-12-24, keeping item 24): in the
  host, at the seams that exist: the request wrapper (`logged_handler`) for HTTP
  requests, `https_server`'s handshake for TLS, the resolvers that report (DNS lookups),
  the mDNS part's observer, the address-change hooks (DHCP), `ntp::full_client`'s
  `on_event` (NTP queries), and the fetcher (the upstream fetch). Where a state is visible
  only inside a library (an NTP query's reply, a DHCP exchange's messages, an mDNS
  probe's rounds, a TLS handshake's steps), the library reports it through an event
  callback in item 24's shape: a callable or an optional observer member, defaulted to
  nothing, so an unset one adds no code and no field; the event is the library's own type
  (an enum or a struct), not log text. The host's callback turns it into a breadcrumb.
  Each library stays usable and testable without `log`. The callbacks: `ntp`'s
  `association_event` gains the kind `replied` (the filter's offset and delay after the
  reply), so a query ends at its reply; `mdns`'s observer gains an optional
  `probe_sent(round, rounds, hostname)`, so a name's claim shows its probes; `dhcp`'s host
  gains an optional `state_changed(from, to, lease)`, so a lease's exchange (discover,
  request, check, bound; renew, rebind; confirm) is one operation.
- **10. The console**: the console sink prints an operation's records as lines tied by
  id, after the level letter and the category: `> #41 label (in #40)` for a start (the
  parent when it has one), `~ #41 state` for a progress, and `< #41 (23 ms) result` for
  an end (`x` in place of `<` for `failed`, the result text "cancelled" for a cancelled
  one). The elapsed time is short: microseconds below a millisecond, a decimal below ten
  milliseconds, whole milliseconds below a second, then seconds with a decimal. The
  markers are ASCII, so the serial console, the display's font and the screen replay
  (`screen_text.py`) all read them. With colours the marker takes the result's colour
  (green done, red failed, yellow cancelled).
- **11. An operation held across a seam that cannot name its token**: an erased hook (a
  context and function pointers, as the fetcher's resolver report) and a part's observer
  that the library copies hold the open operation as its parts (`log::op_parts`: id,
  parent, start), which `op.release()` gives and `lg.resume<L, C>(parts)` makes a token
  again. Parts dropped leave the operation open, without an end; a part that holds an
  operation as a member across its events (an NTP association's query) releases it when
  the part goes, since the event log may go first.
- **12. Parents** (the lead, 2026-12-24): an operation's parent is passed explicitly, never
  taken from an ambient current operation. A handler binds `web::cause` (a value: the id
  of the operation its request is, 0 without an event log), which the request wrapper
  gives the router for the call; `web::basic_fetcher::get` takes an optional cause, so the
  upstream fetch is an operation under its request (its start, its connection, its
  answer). A get without one, and a fetcher whose host reports nothing, pay a test of the
  fetcher's hook. The alternative proposed first, an ambient current operation that the
  request wrapper sets while it resumes the handler inline, was refused: it changes the
  stack depth of every logged request, and the current operation goes stale at the
  handler's first suspension unless every resume restores it. A fetch's lookups have no
  parent yet: `dns::connector` carries no context from the get to its resolver.

## Consequences

- An operation costs a record per start, progress and end: a request with three steps is
  five records where it was one line. Rings sized for one-shot events drop under the same
  load; a host sizes its rings from its own measured peak (12g (j) item 8's test).
- A program that logs no operation pays nothing for this (no code at a call site, no
  field in a record or the logger); one with `level_slots` 0 pays nothing for run-time
  levels. A logger with level slots pays its table and a load and compare per kept call.
- A record of an operation has five fields where an event has six.
- The kinds and the fields are the contract the display ((j3)), the browser ((j4)) and
  any structured sink read; a change to them changes theirs.
- Revisit if renderers need an operation's label at its end without its start (a record
  could carry it, at the end's cost), or if 32-bit ids wrap within an operation's life on
  a real load.

## Amendment A1: a request ends when its response is on the wire; connections (2026-12-24)

Proposed. The owner (2026-12-24): "on native stack, that'll be weird for the request times
to include the ACK. i think it's useful info but the higher-value option is actually going
to be (for HTTP at least) the moment the bytes are queued up to be put on wire." Claude's
reading, the mechanism below, decided under the delegation with the lead's direction (12g
(j3)).
- **The end.** A server request answered over a transport that tells when its bytes are
  handed to the device (the native stack's TCP) ends when its response's last byte is:
  TCP's highest sequence sent (SND.MAX) reaches the end of what was written for it. The
  end keeps the text it had, and its elapsed time is the request's to that instant. A
  response that waits to be sent (the send or congestion window full, the device's queue
  full) adds a `progress` record, "sending" and the status, so a large page shows a step
  while it goes out; a small answer, sent with its write, ends as it did before.
- **Linux sockets** end the request when the answer is written, as before: the kernel
  holds its queue.
- **How it is told, with no poll.** A stream's sent mark (SND.MAX) moves only as the
  stack hands a segment to its transmit function. netstack's `tcp_stream::send_marks`
  reads the marks (written, sent, acknowledged), and `stack::swap_transmitter` puts a
  function in front of the device's and gives back the one it replaced. Which bytes are
  the response's: `http::connection` calls a handler's `response_written()`, when it has
  one, after each response is written whole (a defaulted hook in decision 0108 item 24's
  shape: a handler without it compiles nothing), and the end's target is the written mark
  then. The host (`platforms/web-host/.../delivery.hpp`) ends it at once when the sent
  mark is there already; otherwise it puts its tap in front of the stack's transmit
  function, and each frame passed on reads the waiting connections' marks again, so the
  end comes with the frame that carries the target's byte. With no end waiting the tap
  is taken out, so an idle server runs nothing. Held ends are records from an
  `object_pool` over pages; a pool that refuses one ends the request at once, as does a
  closing connection. HTTP/2 has no such hook yet: its requests end when the answer is
  queued.
- **Cost where no one watches**: none. The marks, `owner()` and `swap_transmitter` are
  inline or unreferenced; hello_minimal and web_app_uefi measure +0 symbol bytes on
  kvm-x86_64 and qemu-aarch64. A program with the event log pays a frame's extra call
  and a read of each waiting connection's marks while an end waits.
- **The acknowledgment** is not shown: the owner calls it useful, but the end is already
  out when it comes, and a console line cannot change once written. The marks report it
  (`acknowledged`); a later record or a sink could show it (12g (j3) keeps it open).
- **Connections.** A server connection is an operation in category `net` from its accept
  to its close ("HTTP client {peer}", "closed after {n} requests"), the parent of
  its TLS handshake and its requests. It is `net`'s, not `http`'s, so a display that
  counts `http`'s done ends as served does not count it. HTTP/3's QUIC connections have no
  operation yet.
- **Alternatives.** The end at the acknowledgment (built first, the lead's direction
  before the owner's: request times then read a round trip longer than the server's
  work); a 4 ms poll of the marks while an end is held (recurring work and a timer, and an
  end late by up to the period); taking the response's bytes from the transport alone
  (the first write after the answer, or until no write is pending: a head written before
  its body ends the request at the head); a `write_option` that completes a write when it
  is sent (every caller's write path changes for one observer); a callback field in each
  connection slot (a pointer per connection where one per stack does); a list of watches
  the stack calls after each connection change (built, then replaced: +102 bytes on
  kvm-x86_64 in every program with netstack's TCP, against the owner's pay-for-use rule).

## Amendment A2: a status states a line's current state (2026-12-25)

A live connection's line showed only that it was open. The lead's direction: give it a
status updated at each request's end, one record per request on the connection's line,
and no new console line ("HTTP/1.1 · 3 requests").

- **`operation::status<"...">(args)`** writes a progress record whose site is marked
  `quiet` (`log::site::quiet`). A sink that draws a line per operation (canvas's zoned
  display) treats it as any progress: the line's state. A sink that prints a line per
  record (the console, text_grid's log sinks, and the /log stream, whose lines are the
  console's) leaves it out, so the console shows a connection's start and end alone. It
  is a progress record, not a new `kind`, so no switch over the kinds changes. The
  browser's waterfall (12g (j4)) would take it from a stream of records, not of lines.
- **The host's use:** after each request's end on a server connection (at once, or when a
  held end's response is sent), the connection's status: "{version} · {n} requests".
  The connection's label is shortened to "{port} client {peer}" so a half-width zone
  shows it whole.
- **Half-width zones.** hello-web's display puts Time beside Network (`zone_spec::beside`;
  stacked on a screen under 1200 pixels wide), so the host's texts in those zones fit a
  24-glyph state: a lookup's end repeats its start ("A pool.ntp.org → 10.0.0.10", "A
  pool.ntp.org: no records of the type"), which the display strips to what it adds (the
  colon too); an NTP query's end gives the offset alone (the elapsed time is its round
  trip, /ntp its filtered delay); the ensemble's line says "{n} sources, offset {offset},
  {f} ppb". The owner (2026-12-24): "i think NTP needs to be able to show more lines.
  perhaps we split horizontally too." Alternatives: a smaller font for those zones (the
  lead's brief: the host's text, not the font); a wider state column (the labels would cut
  instead); a display-only text per record (two texts for one record, and every sink would
  choose).
- **Cost:** a program that never calls `status` has no quiet site; the console's and
  text_grid's `write` read the site's flag (a load and a branch per record). The flag
  sits in the site's padding, so no site grows.
- **Alternatives.** A flag on `progress` (`progress<"...", log::quiet>`): it reads as a
  step marked silent rather than a state; a new `kind::status` (every switch over the
  kinds, the /log stream's names and the screen reader would change for one sink's
  choice); a per-sink filter by category (the console would lose the connection's start
  and end with it); a console line per request on the connection (the console's request
  lines would double).

## Amendment A3: an HTTP/3 handshake is an operation (2026-12-25)

A QUIC connection's handshake showed nowhere: only its requests were logged. The lead's
brief: an operation from the first Initial to the handshake's confirmation, as a host
callback in TLS's shape, with quic and http3 kept free of the log.

- **The seam:** `http3::server::serve(ep, stop, watch)` calls `watch.turned(conn)` after
  each turn of a connection; the plain `serve(ep, stop)` is unchanged, so a host without
  the event log builds none of it. The host's watch (`web_host::h3_handshakes`, built by
  `h3_service::serve` when the HTTPS server's reports are an event log's) keeps a record
  per endpoint slot and reads the connection's state: a new original DCID in the
  handshaking state starts "QUIC handshake from {peer}"; confirmation ends it with
  `handshake` ("handshake, ALPN h3"); a close before it ends it with `handshake_failed`,
  the alert taken from a CRYPTO_ERROR's code (RFC 9001 4.8), the client's when the peer
  closed. Its start is the server's first turn of the connection, just after the endpoint
  took the Initial.
- **Alternatives.** A hook in quic's endpoint or driver at the Initial's receipt (quic
  would carry a host seam for one consumer, and its start would differ by the turn's
  microseconds); an observer type parameter on `http3::server` (every user names it, and
  the class's type changes); events from the http3 session (it exists only after the
  handshake completes, so a failed handshake has none).

## Amendment A4: what a live operation waits on (2026-12-27)

Proposed, the lead's (12g (j5): "what a live operation waits on ("timer, 180 ms left")",
proposed after the owner's "can it be even better?"; nothing records the owner taking this
extra in particular). The shape every library uses, written before the first one changes;
the names are proposals until the first build fixes them.

- **The library's side: a watch.** A library that waits defines, in its own namespace and
  without `log`, its waits as a reader names them (an enum: `peer_window`, `syn_ack`,
  `answer`, `stream_credit`, `connection_credit`, `record_rest`, `peer_flight`,
  `retransmit_timer`, `probe_timer`) and one struct of plain values: what is waited on, a
  deadline on the library's own clock (the timer actually armed: the RTO, the retry, the
  probe interval; unset when nothing is armed) or an amount (bytes waiting, bytes that
  would end it: "12 KB queued, window 0"; a record's N of M), and the peer when there is
  one. Its concept, `wait_watch<W>`: `w.waiting(const wait&) noexcept` when the wait
  starts and `w.waited() noexcept` when the operation resumes. The library calls them
  under `if constexpr (wait_watch<W>)`, so a program without a watch compiles to what it
  is today: no field, no branch, +0 bytes.
- **Where the watch comes from**, one of two, chosen by what the library already holds: a
  template parameter of the waiting call, passed by reference and kept only in that
  call's frame (A3's `serve(ep, stop, watch)` is the precedent: the DNS lookup, the TCP
  connect); or a member function of a handler or host the library already calls, checked
  by the same concept (`dhcp::state_host` and http2's `response_written(stream)` are the
  precedents: HTTP/2's and HTTP/3's credit, DHCP's retransmission, mDNS's probe). Never a
  stored callback, a pointer field, a flag or a `std::optional` in the protocol's object.
- **One record per wait.** `waiting` is called once when the operation starts waiting on a
  thing, and again only when what it waits on changes (another server asked, a new RTO
  after a retransmission); a stall that repeats while the same wait is pending calls
  nothing. `waited` is called once, at the resume.
- **The log's side.** The host's watch turns them into records of the operation it already
  holds: `op.wait<"DNS answer from {server}">(until, server)` (a deadline) or
  `op.wait<"window 0, {queued} queued">(queued)` (an amount), and `op.waited()`. A wait is
  a progress record whose site is marked `wait` (in the site's padding, beside `quiet` and
  `aside`); a deadline goes as the time left at the record's instant, a `duration` field,
  so the deadline is the record's instant plus it and no field type is added. Filtered as
  every record of the operation: compiled out, nothing; off at run time, the token is
  closed.
- **Outputs.** The display shows the wait after the line's state ("probe 2 of 3 · timer,
  180 ms left"), counting down from the deadline at each paint it already makes (the
  once-a-second status refresh, the row's damage), and drops it at `waited` or the
  operation's end; past the deadline and not yet resumed, it shows the wait without a
  time, never "0 ms" or a negative one. `/log`'s feed carries the wait as a line of its
  own marker, which the dashboard's zones show with the same countdown and the page's
  text log leaves out; the console and text_grid's log sinks leave it out, so a busy link
  writes no console line per wait.

What the first builds fixed:

- **Names.** Each library names its own struct and concept rather than one `wait_watch`:
  - `dhcp::wait` (`offer`, `answer`, `check_timer`) and `dhcp::wait_host`, members of the
    client's host;
  - `mdns::wait` (`probe_timer`) and the responder's observer, with `waiting` and
    `waited`;
  - `dns::lookup_wait` (`answer`, the server, the deadline) and `dns::lookup_watch`, a
    parameter of `resolver::resolve(host, type, token, watch)`;
  - `net::tcp_wait` (`syn_ack`, `peer_window`, `acknowledgment`; the bytes queued, the
    peer's window and the RTO or persist deadline) and `net::tcp_watch`, a parameter of
    netstack's `tcp_connect(to, token, watch)` and `tcp_stream::write(..., watch)`, passed
    on by `dns::connector::connect_watched` and, for a reported fetch, by `web`'s
    `basic_fetcher`; `tcp_stream::send_wait()` answers the same for a response the host
    holds unsent;
  - `tls::read_wait` and the pump's `read_wait_hook`;
  - `http2::window_wait` (the stream's or the connection's window, its credit, the bytes
    held, the `window_timeout` deadline), told through the handler's
    `window_waiting(stream, wait)`.

  The log's side is `op.wait<S>(until, args...)`, `op.wait<S>(args...)` and `op.waited()`,
  a site marked `wait_mark::until`, `amount` or `over`.
- **The call is a statement of its own** under `if constexpr`. A helper that returned the
  deadline, used inside a `co_await`, grew `dhcp_cost`'s GCC frame by 16 bytes for a host
  without the hook.
- **A wait whose operation goes on writes its end, which `/log` does not keep.** The
  operation's next record (its progress, its end or another wait) takes a wait away on the
  display and the dashboard. Where that record can be long in coming after the wait ends
  (a held response sending again: TCP's send wait, HTTP/2's window wait, a TLS record's
  rest), the host writes `op.waited()` at the resume, and the display drops the wait at
  once. `/log`'s feed skips it at intake (`log_feed_sink`): a "resumed" line per wait
  would fill its ring with lines no later reader needs and push out the boot's. The
  dashboard, a reader of `/log`, keeps such a wait until the operation's next record.
- **A wait is told once its cause has happened**: mDNS's after the probe's send, DNS's
  after the query has left. A wait told before the send was taken away at once by the
  probe's own progress.
- **Where the host has no operation of its own** (a TCP send), the wait goes on the
  operation already live while it lasts: a fetch's for its SYN-ACK, a request's for its
  response's unsent bytes or its HTTP/2 window.
- **Not built yet** (phase 12g, the item's open sub-items): HTTP/3's credit, whose
  deadline restarts at every octet QUIC takes and whose cause (stream credit, connection
  credit or acknowledgment) quic does not yet tell; a TCP send wait under TLS; a
  dual-stack fetch's connect.

Evidence for A4:

- The library without a watch:
  - `dhcp_cost_runs` and `dns_cost_runs` print the same frames on linux-gcc and
    linux-clang.
  - hello_minimal and web_app_uefi are +0 bytes on kvm-x86_64 and qemu-aarch64 against
    the merge base 6cecdd276cf6. fridge_uefi, which links the resolver without the event
    log, is +0 on kvm-x86_64.
  - hello_web_events, whose fetcher's lookups take no watch, is +69 bytes in
    `lease_resolver::resolve`: Clang inlines `lookup`'s ramp there, and the resolver's
    own code keeps its sizes.
- hello_web, which takes every wait, grew 5,820 bytes on kvm-x86_64 and 6,700 on
  qemu-aarch64.
- The deadline shown is the armed one:
  - `dns_test` compares each wait's deadline with the server's log of the query.
  - dhcp's `dhcp_lease_times_test` and `dhcp_refusal_test`, and mdns's `mdns6_test`, ask
    for each deadline.
  - `canvas_wait_test` and `hello_web_dashboard_waits` show no time under a millisecond
    or past the deadline.
- On kvm-x86_64, `hello_web_qemu_no_rtc` reads "offer, 5.0 s left" from the lease's
  screen row before any DHCP server answers.
- TCP and HTTP/2: `netstack_watch_test` asks for the SYN-ACK's RTO, and a closed window's
  deadline as `send_wait()` gives it (due, not past, not unset); `http2_window_test`
  compares the told deadline with the reset's instant. `http2_hello`, without the hook, is
  +0 on linux-gcc and linux-clang, and hello_minimal and web_app_uefi stay +0; hello_web's
  .text grew 7,056 bytes on kvm-x86_64 and 8,192 on qemu-aarch64 for every wait of the
  batch. Under a bulk of keep-alive GETs on kvm-x86_64, base and branch interleaved twice,
  the busy share and the records per request (3.00) did not move.

## Evidence

- The token is at most 24 bytes on both pointer widths: `static_assert`s in
  `tests/freestanding/log_probe.cpp` (built on qemu-cortex-m, qemu-riscv32, kvm-x86_64
  and qemu-aarch64) and `libraries/core/log/tests/log_footprint_probe.cpp`; a check in
  `log_operation_test` on linux-gcc.
- A compiled-out operation's start, progress and ends are no larger than an empty
  function (`log_call_site_footprint`'s `probe_operation_compiled_out`).
- Coroutine frames (`tools/frames/frames.py list`, the images against the merge base
  9bfd1c04df72, Clang). Compiled out (hello_minimal, no event log): all 24 frames the
  same on kvm-x86_64 and qemu-aarch64. Compiled in (hello_web, every operation at info),
  kvm-x86_64 then qemu-aarch64: `http::connection::one_request` 11216 -> 11272 and 12440
  -> 12496 (+56: the request's token in its report); `stream_request` +40 on both;
  `https_server::run_tls` 13040 -> 13128 and 14448 -> 14536 (+88: the connection's +56
  and the handshake's token); `tls::stream_state::run_handshake` 568, unchanged. Off at
  run time is the compiled-in frame: a level is a test at the call, not a member.
- Images (`footprint.py diff --symbols`): hello_minimal +0 on kvm-x86_64 and
  qemu-aarch64; hello_web +20,968 symbol bytes on kvm-x86_64, +18,878 on qemu-aarch64
  (the console's operation line and elapsed time, 32 more sites, the stamped `push`
  instantiations, the hosts' operation calls), its EFI file 1,701,888 -> 1,720,832 bytes.
- Ring peaks in the twins (`peak_recording`): hello.cpp's boot with the NTP ensemble and
  1, 4 or 8 requests at once 14, 14 and 18 records; the events app with 1, 4 or 8
  fetching requests at once 3, 12 and 18; log's 64-record ring kept, the tests holding
  the peak to half of it.
- `log_bench` (2026-12-24, i7-4810MQ, linux-clang, under the lock at a load of 0.96 to
  0.99, fastest median of five): an operation (start and done, a field each) 12.6 ns
  drained to a null sink, 0.4 ns with its category off at run time, 0.3 ns compiled out;
  an event 5.9 ns, 7.3 ns through a logger with run-time levels, 0.4 ns off at run time.
