# 0293: More, write and flush: what a write says to the layer below

- Status: proposed
- Date: 2026-12-31
- Phase: 16
- Governs: `libraries/io/async-io/`, `libraries/io/simulation/`,
  `libraries/security/tls-stream/`, `libraries/net/tcp/`, `libraries/net/netstack/`,
  `libraries/net/http/`, `libraries/net/http2/`, `libraries/net/http3/`,
  `libraries/net/quic/`, `libraries/net/web-server/`, `hal/linux/uring/`,
  `hal/windows/iocp/`, `hal/windows/rio/`, `hal/virtio/`, `hal/e1000/`

Of this, steps 1 and 2 are built: today's counts, as tests; the names, the contract, the
defaults and the simulated stream's report. **[T]**: counted by them. **[C]**:
read or counted from the code. **[M]**: from memory, to be measured first. It
replaces 0027's `write_option`.

## Context

The owner, 2026-12-31 (all of it: `plan/adhoc/phase-16-details.md`): `more` is "a promise
that the caller will eventually flush". "Write allows it to go to the next layer. That is
all." "Flush can't lie." "The H2 layer itself should be in charge: if the user doesn't
flush, it flushes on maximally coalesced packets and in big batches, and finally when it
has no more callers waiting with bytes." "Ending a response with 'more' is perfectly
fine."

### Today [C]

`none` is the default everywhere. `f+s` is `flush_and_shutdown_write`.

| Layer | `none` | `flush` | `f+s` |
|---|---|---|---|
| HTTP/1.1 (`server_response.hpp:573`) | whole answers; a stream's bytes wait for a full buffer | `flush()` sends the buffer | an answer that closes (`server.hpp:465`) |
| HTTP/2 (`server_impl.hpp:331`) | every write to TLS or TCP | never passed down: a handler's flush wakes the loop, which writes `none` at a later pass | not used |
| HTTP/3 (`response.cpp:23`, `:44`) | not used | every piece, for QUIC's `none` holds | the last piece |
| QUIC (`send.cpp:82`, `streams.cpp:115`) | holds under a packet's worth, for good if nobody flushes | marks the stream; goes at the connection's turn | the same, with FIN |
| TLS (`stream_state.hpp:138`, `:425`) | seals and sends at once, unless a write below is under way | the same, and waits until TCP took it | and close_notify |
| TCP (`stack_streams.cpp:297`, `tcp_output.cpp:426`) | at once with `nodelay` (`net::machine` sets it), else Nagle | at once | FIN on the last segment |
| virtio (`net_impl.hpp:277`), e1000 (`nic.hpp:451`), NetVSC (`vmbus_channel.cpp:53`) | no level: each frame tells the device, unless virtio's said no need, or NetVSC's host is still reading | | |
| io_uring (`net.hpp:104`) | submitted at the loop's next poll | the same; its comment "the kernel does not hold our bytes" is wrong while Nagle is on, its default (`net.hpp:184`) | a linked shutdown |
| IOCP (`net.cpp`, `submit_send`) | one `WSASend` at once | the same | then `shutdown` |
| RIO (`stream.cpp:278`, `:299`) | deferred, committed at the loop's next poll | the same | the same |
| Simulated (`devices.cpp:159`) | sent, counted | the same | end of stream |

So `flush` is not "now" in HTTP/2, HTTP/3, io_uring or RIO. **One HTTP/2 answer over TLS**
on `net::machine`: segments of 1,448 bytes (TCP's timestamps take 12), no segmentation
offload (only test services turn it on), the client's windows large enough. Frames,
records, segments and notifications are counted by `web_server_units_test` [T], whose
table has more rows and the goals; the other lines are arithmetic [C].

| | 200 bytes | 200 KiB in 4 KiB buffers | the same, all units full |
|---|---|---|---|
| HTTP/2 frames | 2 | 63 | 14 |
| Writes to TLS (16,384 bytes) | 1 | 13 | 13 |
| TLS records | 1 | 51 | 13 |
| TCP segments | 1 | 156 | 142 |
| Notifications, native | 1 | 156 | one a batch |
| `send` operations on Linux | 1 | 51, one at a time: about 51 `io_uring_enter` if alone | 13 |

Not full: every record (`plain_` is 4,096 of 16,384 bytes, `https.hpp:211`), 43 of the 156
segments (the last of a record, and what is before and behind each place where the 16 KiB
send ring was full: every 16,384 bytes), and every DATA frame (4,096 a buffer; never over
16,375, for the 9-byte header is in the same 16,384). Small answers lose nothing there
while each connection has one at a time: their cost is one notification each. Of 32 that
are ready at once on one connection, 64 frames go in 3 records, 7 segments and 7
notifications, where 1, 7 and 1 would do.

### What can go wrong

| | `more` | `write` | `flush` |
|---|---|---|---|
| Hang | nobody redeems it: a handler awaits something else, or the bytes vanish (a reset); its completion waits for the promise; it is held behind a closed window | the core sleeps with a TCP tail unsent or frames untold; a full ring is never told of | an empty flush leaves a tail that the kernel holds |
| Reorder | a later write passes a held tail | two senders on one connection; joined writes gathered in another order | an inline sender passes frames already encoded (HPACK breaks) |
| Lie | can't: it only permits | held past the turn: by Nagle, or QUIC | it only wakes a loop; another core has the card |
| Starve | a batch without a bound | one stream fills every unit | a handler that always flushes goes before the others |
| Double send | a canceled write is repeated | a joined send that was cut short is counted to the wrong write | the loop and the flush take the same bytes |
| Use after free | borrowed bytes kept after completion | the same, in a card's batch; a connection freed while in the list of tails | the connection ends while an awaited flush is suspended |

## Alternatives

- **Repair the three options.** `none` can't tell a pause from an end: TLS and TCP guess.
- **`flush` at the end of the pass.** Cheaper; the owner refused it, for it lies.
- **A timer that redeems promises.** It delays lone answers and hides a forgotten flush.

## Decision

### The contract

- **1. `more`:** hold it if you like, I'm not done. The callee must complete the write
  **without waiting for the promise**, since the caller goes on only after that. It may
  send any of it at any time. The caller owes a later `write`, `flush` or end.
- **2. `write`:** don't hold it. It ends the holding in the layer that it is called on,
  and that is all: these bytes, and all before them in the order, are the next layer's.
  **It sets no boundary below.** The next layer judges for itself: it may join them with
  others that come in the same turn, and sends them unasked when it is dry (item 12). So
  three small writes in one turn may be one packet, and a lone one still leaves in its
  turn.
- **3. `flush`:** to the wire now. Before the call suspends or returns, these bytes and
  all before them in the order are with the device or the kernel, and it is told. It never
  waits for another caller, a batch or a pass. Others' bytes may ride along if that delays
  nothing. At an HTTP response the promise is the awaited `flush()`'s, and that of an
  awaited write with `io::flush`. A slice's `write` doesn't wait, so with `io::flush` it
  goes before what is only `more`, at the handler's next wait (the lead's decision,
  2026-12-31, with steps 7 and 8 below).
- **4. What `flush` can't pass:** the peer's windows (HTTP/2, QUIC, TCP), the congestion
  window, a full ring, and what its connection passed down earlier. Bytes stopped there
  keep the mark and go, at once, when it opens. **The caller isn't told:** completion says
  "taken". A write that finds no room waits, as today. Who must know can ask our TCP
  stream already: `send_marks()` has `sent == written` when all has left. QUIC's
  `unacknowledged()` says more (0: arrived). TLS, HTTP and the systems' sockets have no
  such question.
- **5. Completion** is 0119's at each level: the memory is the caller's again (a layer
  that holds borrowed bytes has copied them). It never means sent or delivered.
- **6. Order.** Bytes of one stream never pass each other, whatever their levels. In
  HTTP/2 and HTTP/3 a flushed stream may pass other streams' bytes that are not yet in
  frames.
- **7. Errors and cancellation.** An error after the bytes were taken comes with the next
  operation, as today. Cancellation takes back only what was not taken, and a write
  canceled in the middle breaks the output (0119). A failed stream owes nothing.
- **8. The end is a mark, `end`, beside the level,** and forces nothing. Nobody can redeem
  a promise after it, so with one caller `more` and `end` count as `write`; in HTTP/2 and
  HTTP/3 the connection redeems it. `shutdown_write()` redeems as `write` does; `abort()`
  and a reset drop what was not sent. **`close()` and destruction promise nothing:** `more`
  is the caller's promise, so one who closes without an end has broken it, and the bytes
  may arrive or not. Our TCP still sends them; TLS drops them, as its `close()` is a
  truncation in any case. Alternative: every stream sends them at `close()`; on RIO a write
  that is still pending there turns an orderly end into a reset.
- **9. Nagle is off by default** in `tcp`, `uring` and `iocp`, as `net::machine` and the
  Linux and Windows networks set it, and stays an option. It holds bytes until the peer
  answers, past the turn, and in a system's socket `flush` can't pass it. In our TCP, item
  15 joins what comes in one turn. **On a system's socket it costs:** a program that
  awaits each small write sends a segment for each, where Nagle sends the first and joins
  the others until the peer's acknowledgment. Item 10 joins only what is queued together.
  Alternative: leave it on for raw `uring` and `iocp` sockets, and each flush switches it
  off; then an unmarked second write waits for the peer. RFC 9293 recommends Nagle
  (SHLD-7): the matrix's row changes.

### Each layer, and what it passes down

| Layer | `more` | `write` | `flush` |
|---|---|---|---|
| HTTP/1.1 | gathers; passes `more` while the next whole request is here | passes `write` | all that is held, `flush` |
| HTTP/2 | in charge: full buffers go with `more`; dry, the rest with `write` | its frames go down at the connection's next turn, full or not: `more` if other streams have bytes, else `write` | that stream's frames at the connection's next turn, `flush`; the awaited flush waits for that |
| HTTP/3 | in charge, for all streams of the connection: full datagrams go; the rest waits while the tasks that are ready run once, as long as they bring more and 16 times at most, and goes when dry. The tail of a full stream buffer waits for the acknowledgments that give its writer room | its bytes go at the connection's next turn, and what the others wrote with them | the same, and the awaited flush waits for the packets to be with the socket |
| QUIC | a raw stream's: full packets go; a tail is held until its caller redeems it, for that is the caller's promise (item 16; the owner, 2026-12-31: "It's a promise that the caller will eventually flush"). No turn of the connection ends the wait. Only for a caller that writes for all streams and says so (`share_packets()`: HTTP/3's server) do they share packets, and that caller releases them | goes at the connection's next turn, in a packet with others' bytes | this connection's packets, at the driver's next turn; the awaited flush waits for that (step 8). Of a flush that the full send buffer cut, the end of what was taken (less than a packet) stays until its writer writes again or has heard of room: the call took a part, so the promise of the whole write is still open. Bytes of a flush that was taken whole never wait for it |
| UDP socket | the next datagram joins the batch (`UDP_SEGMENT` later) | the batch goes | at once |
| TLS | copies into the open record; full ones go with `more` | seals, with what gathered while a write below was under way; passes `write` | seals; passes `flush` |
| TCP | full segments go; a shorter tail is held until redeemed | in charge: full segments go; a shorter tail joins what else comes in this turn, and goes when dry. To the card with `more` | all that the windows allow, at once, and tells the card |
| Card's driver | queues the frame | queues and tells | tells of all that is queued |
| io_uring | as `write`, until step 5 (item 11) | submitted before the core sleeps, in one system call for all connections; joined with what is queued on this stream from step 5 on | submitted before the call returns, others' too; a system call for each |
| RIO | as `write` | committed before the core sleeps, one call for each stream | committed before the call returns, that stream's alone, as far as `stream_options::sends` has places |
| IOCP | as `write` | one `WSASend` at once; what queues behind it goes together | the same |
| Simulated | sent, or held where a test asks; reported if left | sent | sent, and what was out by then is recorded |

- **10. On a system's socket.** Where it can't hold (IOCP), `more` goes at once: no lie,
  since it only permits holding. `flush` ends where the call returns, with `TCP_NODELAY`
  on; the kernel's buffer may then hold megabytes of this connection's earlier bytes in
  front (in `net::machine` the 16 KiB ring at most). An `io::stream` may have several
  writes outstanding: on io_uring its queue becomes one gathered `send` when the ring
  submits, which costs a lone write nothing, for it left there before too; over IOCP the
  first goes at once, and what queued behind it goes together. Alternative: a `send` for
  each, as today.
- **11. `more` on Linux is `MSG_MORE`, once step 5 has measured it.** An empty `send`
  doesn't release what it held, setting `TCP_NODELAY` again does **[M]**. Not holding
  costs a short segment for each full HTTP/2 buffer: for the 200 KiB above in full
  records, 150 segments and not 142, if the kernel joins nothing by itself.
- **21. TLS seals at each `write`,** not at the end of the turn. Three small writes in one
  turn are three records in one segment: 44 bytes and two seals more than one record.
  Waiting for the turn's end would need a hook into a loop, and `tls-stream` knows none;
  and each lone answer would pay for it. Who wants one record says `more`; HTTP/2 hands
  over one buffer anyway. Alternative: seal at the end of the turn, which on a system's
  socket saves a segment too: there the first record leaves alone, and the other two
  writes share one.

### "None of its callers has bytes waiting"

- **12. A layer with several callers is dry** when no caller has given it bytes that may
  go now. It looks at bytes that it has, never at what a caller may do. Dry, it holds
  nothing, `more` bytes neither. **While it owes the layer below a `more`, it suspends for
  nothing but that layer:** first it writes the rest, or an empty `write` if the bytes
  vanished. TCP has one caller and is in charge of what was given with `write`; its
  caller's `more` it holds until that is redeemed. **A caller that is ready to run may be
  one with bytes:** so HTTP/2 is dry when a round of what is ready brought it nothing. It
  lets the ready tasks run once more as long as each round brings `more` bytes, 16 rounds
  at most, and not when an end, a `write`, a `flush` or a control frame is to go. That is
  no guess at what a caller will do: a round waits for no timer and no peer.

| Layer | Callers | Dry when |
|---|---|---|
| HTTP/1.1 | pipelined requests, a streaming handler | no whole next request in the input (`next_request_complete`); a handler: item 13 |
| HTTP/2 | streams | every whole frame received is handled, every ended handler and post taken, `next_stream()` is 0, nobody woke it, and a round of the ready tasks brought nothing: just before `read_more` in `server_impl.hpp`. Bytes behind a closed window don't count |
| QUIC, HTTP/3 | streams | its turn finds no stream with bytes that the windows allow |
| UDP socket | connections | no connection is ready, or 64 datagrams wait |
| TCP connection | one, with several writes in a turn | the stack's `poll()` ends: whoever was ready in this pass has had their turn |
| Card | connections of one core | the core's pass ends, the ring is full, or N frames wait |

| Rejected definition | What hangs |
|---|---|
| No handler is running | one awaits a database: finished answers of others wait with it. One awaits a message that the client sends only after the held answer: for good |
| No stream has unsent bytes | one stream's window is closed, and the client opens it only after it read the held answer of another: for good |
| Who said `more` counts until it writes again | a chat handler writes with `more` and awaits the client: for good |
| The server, or its loop, is idle | under steady load that never comes: every connection's tail |
| A timer ran out | nothing, but each lone answer waits for it |

- **13. A streaming handler's short write** must be visible to its connection. The first
  byte in an empty buffer posts a node to the ready queue (`executor::post`); when that
  runs, the handlers that were ready before have had their turn, and the rest goes with
  `write`. No timer. Today such bytes wait for the handler's next flush, however late.
- **14. The bound under full load.** First bytes wait for what is ready in that turn, or
  until a unit is full; frames until N wait or the pass ends, at most 64 resumptions later
  (`event_loop.hpp:24`). HTTP/2's `more` bytes wait for 16 such turns at most, and only
  while each brings more. **A handler that computes without awaiting is not bounded.**
- **15. The end of the stack's `poll()`** sends TCP's tails and then tells the card, which
  is also told at N frames and before "full" is returned. A connection with a tail given
  with `write` stands in a list, as one with blocked output does, until the tail has gone
  or the connection has ended. **Why nothing hangs, without a timer:** while the list
  holds one or a frame is untold, `next_deadline()` says "now", as it does for a queued
  wakeup (`stack.cpp:143`), so no loop that keeps the stack's contract can sleep before
  the next `poll()`. That empties the list: each tail goes to the card, or stays for a
  window or a full ring, whose timers exist. So a lone write outside a pass (before the
  loop runs, from another source's turn) leaves in the next `poll()`, at once. **A lone
  answer** is written in the ready work before `poll()` or inside it, and leaves in the
  same pass: it waits only for what else was ready. A driver without batches is told of
  each frame, as today. Alternative: a short segment for each `write`, as today with
  `nodelay`.

### Defaults and names

- **16. With one caller (TLS, TCP, a raw QUIC stream): `write`,** so a hang needs a typed
  `more`. Alternative: `more`, redeemed by a read that suspends. It costs each read a
  branch, and a program that waits for a timer still hangs.
- **17. At an HTTP response: `more`,** in all three versions, which is safe there by items
  12 and 13. Alternative: `write`, up to a packet for each small piece.
- **18. `io::more`, `io::write`, `io::flush` and `io::end`** are values. `|` adds `end`;
  `io::more | io::flush` doesn't compile. `flush()` alone sends what is held.

```cpp
void operator()(const http::request&, http::response& to) { to.write("hello"); }

while (co_await file.read(piece))       // a big body: full units go as they fill
  co_await out.write(piece);
co_await events.send({.data = price});  // server-sent events: `send` is a write, and
                                        // `events.flush()` sends now (0117 A3)
co_await out.write(tick, io::flush);    // an HTTP/2 message whose time matters
co_await peer.write(header, io::more);  // raw TCP: the body comes next
co_await peer.write(body);              // both leave, in one segment if they fit
co_await peer.write(goodbye, io::end);  // and the peer reads the end
```

### Pay for use, and tests

- **19.** The level is the byte that is passed today. TCP needs a mark for a held tail (4
  bytes at most), the list's two pointers in each connection and a branch where it sends a
  tail; TLS a bit. The card's batch is an optional concept: `try_transmit` with a level,
  and one `noexcept` call that tells. The awaited flush and item 13 exist only for
  streaming handlers. `footprint.py diff` must say +0 without TCP. **An image with TCP
  pays,** levels used or not. Step 3, against the main before it: 2,368 bytes of code for
  an image with TCP (`mq_http_uefi`), 2,928 with TLS and the event log too (`hello_web`,
  361 of them TLS's). A program with UDP alone (`netstack_example`) pays 18 bytes and one
  indirect call for each `poll()`, since a table that its protocols choose says which one
  it has.
- **20.** Each test finds a fault that is planted for it:

| Test | Shows |
|---|---|
| Shared contract suite, every stream | `more` completes though nothing follows; order over mixed levels; `end` with each; cancel in the middle; `shutdown_write()` redeems; after `flush`, before the loop runs again, the device was told |
| Exact counts in simulation | frames, records, segments and notifications of the two answers above, and of 32 answers on one connection |
| Three writes of 100 bytes in one turn, no level | on our TCP one segment of 300 bytes and one notification; through TLS 3 records, one segment of 366 bytes, one notification; with `flush` on each 3 segments and 3 notifications. On io_uring's `io::stream` one `send`; through TLS on a system's socket 2 records and 2 sends |
| A lone write | leaves in the pass that wrote it; written outside a pass, `next_deadline()` is "now" and the next `poll()` sends it; the clock doesn't move in either |
| Promised bytes left | the simulated stream fails a test that destroys it, or stalls, while it holds `more` bytes |
| Each hanging case above | on HTTP/1.1, HTTP/2 and HTTP/3 |
| The twins, with link faults and small windows | every answer whole, nothing stalls |
| Suite rows that should move | `at-once` by HTTP/2 and HTTP/3; `plaintext`, `json`, `cached-queries` on KVM and Hyper-V |
| What must not get worse | P50 and P99 of one connection at a low rate: the suite's load tool with `--scenario plaintext --connections 1 --rate 1000`, by HTTP/1.1 with and without TLS, HTTP/2 and HTTP/3, against vtr's server on Linux, KVM and Hyper-V, old and new by turns. The suite's row `one` asks on one connection too, again as soon as it has the answer |

## Steps

Each is merged alone. Documents go in the commit of their code.

| Step | Files | Documents |
|---|---|---|
| 1. Today's counts, as tests: built. Each later step that gains something changes the table there | `web_server_units_test` in `libraries/net/web-server/` | this record's numbers |
| 2. Names, contract, defaults, the report of the simulated stream; else the same behavior: built. `write_level_contract.hpp` asks every byte stream; what one of the steps below brings is a named case that fails in its test until then | `libraries/io/async-io/`, `libraries/io/simulation/`, and the 193 files that named `write_option` | `concepts.hpp`, `stream.hpp`, guide of `async-io`; 0027 superseded |
| 3. TCP and TLS hold `more`; TCP joins a turn's writes and sends the tails at the end of `poll()`; Nagle off in `tcp`: built; a lone answer pays nothing that showed ("What a lone answer pays"). An answer that waits for its turn's end is not "sending" in the event log, which now looks at a connection only when the stack did something with it (0244 A1) | `libraries/net/tcp/`, netstack's `stack_streams.cpp`, `stack_tcp.cpp` and `stack.cpp`, `libraries/security/tls-stream/` | their guides; RFC 9293's row |
| 4. HTTP/1.1 passes `more` with each piece of an answer but the last, and with held answers in front of the next: built. HTTP/2 passes `more`, and `write` when dry; item 13 for its streams. io_uring and RIO flush at once: built. Eight HTTP/1.1 connections on io_uring that ask in one moment take 4.0 system calls for answers that keep them, as before. For answers that close them they would have taken 11.7, for these went with `flush`: they go with `write` now and take 6.0. So do the requests of the plain HTTP/1.1 client, `memcached` and `postgres`, which wait for nothing but the turn's end | `libraries/net/http2/`, `libraries/net/http/`, `hal/linux/uring/`, `hal/windows/rio/`; the last writes of `memcached` and `postgres` | their guides |
| 4a. A finished pipelined answer (0052) no longer waits behind the next request's handler (item 12): built. It waited a second behind a handler that sleeps for one, and for good behind one that waits for the client's reaction to it. Only when an answer is held, the connection resumes the handler's coroutine itself, gets control back at its first suspension, and sends what is held then; a handler that ends without suspending keeps the batch. In front of a streamed request it goes before the handler begins, which writes to the stream itself: one more send there, and never two writers. `more` between answers joins it only if a row shows a gain: 16 small answers over TLS showed none | `libraries/net/http/` | guide of `http` |
| 5. Full packets on the systems' sockets. First measure item 11: segments for the 200 KiB answer with and without `MSG_MORE`, and what releases a held tail. Then `more` holds on Linux, or this record says why not and the segments that it costs. An empty `send` doesn't release `MSG_MORE`, and TLS lets go of what it gave with `more` by an empty write: this step brings the socket a release of its own. Queued writes go as one `send`; Nagle off in `uring` and `iocp` | `hal/linux/uring/`, `hal/windows/iocp/`, the adapter in `libraries/io/async-io/` | guides of `uring` and `iocp`; items 10 and 11 |
| 6. The card's batch, one core ([counts and a proposal](../../plan/adhoc/phase-16-card-batches.md)). Two things that step 3 leaves to it: many short writes of one turn that together fill several segments go as one TSO frame, not one for each full segment; and one write of full segments and a tail costs one output, not two (the full ones in the write, the tail at the turn's end), counted in frames and notifications for a write of 4,000 bytes with TSO | `concepts.hpp`, `hal/virtio/`, `hal/e1000/`, netstack's `poll()` | guides of `netstack` and `virtio` |
| 7. HTTP/2's flush without an await: closed without the change (the lead's decision, 2026-12-31). A second sender could keep the promise only sometimes, and its `bool` couldn't say when; `co_await out.flush()` before a long computation keeps it, and the guides say so. [The design](../../plan/adhoc/phase-16-http2-levels.md#step-7-a-flush-without-an-await) has the table of who sends against each event. What is left is item 13 for a streaming handler of HTTP/1.1, which rooms (0294) bring | none | guides of `http`, `http2`, `web` |
| 8. QUIC and HTTP/3. Built: the awaited flush waits for the driver's turn ([who waits for whom](../../plan/adhoc/phase-16-http2-levels.md#step-8-first-part-http3s-awaited-flush)); several sends on their way at once; rounds, so that no handler's `more` holds past what is ready. A raw QUIC stream's `more` is its caller's promise, and stays (item 16). Left: UDP batches below us, and larger datagrams ([counts and steps](../../plan/adhoc/phase-16-quic-batches.md)) | `libraries/net/quic/`, `libraries/net/http3/`, the sockets | their guides |
| 9. Records of 16,384 bytes (12 KiB more a secure connection, or sealed from HTTP/2's buffer); whole DATA frames | `libraries/net/web-server/`, `libraries/net/http2/` | guide of `web-server` |
| 10. After 0292's merge: its item 17, a flush from every core, segmentation offload in production images | `hal/hyperv/`, `hal/hyperv-board/`, `libraries/net/net-config/`, netstack's steering | guide of `net-config`; 0292 |

### What step 4 is judged by

Eight streams of one HTTP/2 connection write 20 pieces of 50 bytes each, a piece in each
of 20 turns 10 ms apart: 8,000 bytes (`web_server_units_test`, "eight streams"; the
simulated card, GCC and TLS, one run of each row, since its clock is simulated too).

| How they write | Frames | Records | Segments | Of these, ending inside a record | Tail loss probes | Bytes on the wire |
|---|---|---|---|---|---|---|
| all `more` | 16 | 3 | 6 | 5 | 0 | 8,878 |
| all `write` | 176 | 21 | 21 | 0 | 2 | 11,656 |
| `more`, and one stream flushes its fifth piece | 17 | 3 | 7 | 5 | 0 | 8,947 |
| `more`, and one stream pauses for a second after its fifth | 16 | 3 | 7 | 5 | 0 | 8,944 |
| the same pause, the others `write` | 156 | 22 | 22 | 0 | 2 | 11,570 |

| | Today | After it |
|---|---|---|
| a. `more` of all streams, 10 ms between their pieces | each stream's bytes stay in its own writer until its answer ends: the first of 8,000 bytes leaves in the last turn, in 6 segments | each turn's 400 bytes leave as it ends, in one segment with one DATA frame for each stream: about 21 segments, as with `write` |
| b. `more` of all streams, each writing its next piece as soon as it had its turn, 8 streams and 64 | as a: each stream's bytes stay in its writer. 8 streams: 3 records, 6 segments. 64 streams with 64,000 bytes: 17 records, 49 segments. With `write`: 21 and 21, 22 and 60 | the rounds of the ready handlers go together, 17 at most (item 12): 4 records and 8 segments for 8 streams, 18 and 49 for 64. `write` stays as it is |
| c. A `flush` | takes the 250 bytes of its own stream, in a segment of 318; the 250 that each of the seven others holds stay | takes along what the others wrote in that turn ("giving packet providers with available data a ride on the same i/o"); of earlier turns nothing is held |
| d. A stream that is quiet | keeps its 250 bytes for its whole pause, whatever the others send | nothing of it is held past its turn |
| e. Where a record ends | five of six segments end inside one, so the client opens nothing of these until the next arrives | a record ends where a packet does, by the size that the layer below names |

**a to d are this record's step 4, by items 12 and 13. e is 0294's item 9** (its step 4):
TCP, TLS and HTTP/2 each answer how many bytes fill the packet that is begun.

**Row a costs segments on purpose.** An idle connection sends what it has, `more` or not;
a busy one fills packets. So an event stream that writes with the default no longer keeps
its lines back. The price is paid by an answer that waits between its writes, for a
database say: its parts go in more frames and segments when nothing else is ready. Step 4
counts that.

The first table and "Today" are from before HTTP/2's part was built; the counts since, and
why a byte waits for 16 rounds at most, are in `plan/adhoc/phase-16-http2-levels.md`.

**Where the held bytes lie:** in each stream's own buffer, as today, and with rooms (0294)
in the stream's list. The connection sees them there: it has a pointer to each stream's
writer, and both are on one core. What it lacks is a turn that takes them all.

## Consequences

- **HTTP/2's true `flush` is hard:** a second sender where there is one loop today.
- **On several cores `flush` lies until step 10:** core k's frames wait for core 0, which
  has the card. The guide says so until then.
- A test that looks for a short segment right after a `write` polls the stack first, or
  flushes.
- Every stream outside the tree changes at step 2.

## What is not known

| Question | Measurement |
|---|---|
| Do fewer signals raise Hyper-V's packets a second, or does its switch charge for each packet? | not to be measured: a frame takes 0.2 to 0.8 signals already, and few can be joined (0292, "What stops the machine"), so step 10 has no signal of its own on Hyper-V |
| N of item 15 | rate and P50 at 8, 32 and 64 frames, 1 and 128 connections |
| What does a lone answer pay for leaving at the end of `poll()`, tail and telling? | The tail, step 3: nothing that showed on KVM and Hyper-V; not measured on Linux. The telling: the same measurement at step 6 |
| Does Windows join RIO's deferred sends into full segments? | a capture of three small ones in one commit |
| Does `io_uring_enter` send at once when there is room? Is item 11 right? | a capture's times against the call's; a small program for each claim |
| How long does a flush stand behind a full kernel buffer? | time to the wire with a slow reader, with and without `TCP_NOTSENT_LOWAT` |
| Do 16 KiB records delay a page's first bytes on a slow link? | time to the first whole record, against 4 KiB |
| What do an awaited flush and item 13's node cost? | `insn.py`, on a handler that flushes each small piece and one that never does |

## Evidence

### What a lone answer pays

2026-12-31, one connection, `plaintext` at 1,000 requests a second, six starts before step
3 and six after it, by turns, a Ryzen 9 5950X. Before / after, the mean of the starts:

| | P50 on KVM | P99 on KVM | P50 on Hyper-V |
|---|---|---|---|
| HTTP/1.1 | 168 / 170 us | 430 / 455 us | under 388 / 388 us |
| HTTP/1.1 by TLS | 173 / 174 us | 485 / 479 us | under 390 / 394 us |
| HTTP/2 by TLS | 178 / 177 us | 479 / 461 us | under 398 / 397 us |
| HTTP/3 by TLS | 182 / 181 us | 486 / 455 us | 427 / 426 us |

No difference is shown in any of them. A change of the P50 would probably have shown from
6.0, 3.7, 4.0 and 3.1 % on in KVM's rows, and from 2.6 % on in HTTP/3's over Hyper-V; of
the P99 only from 14 to 31 % on. "Under": the load tool's own delay is over half of that
time, so the rows can't tell two servers apart.

### Counts

Read at 79eacb323. Step 1's counts, on 2026-12-31, are the same with GCC and Clang. They
differ from the arithmetic that stood here in the segments of 200 KiB: 156 and not 151 (it
took 1,460 bytes for a segment, and left out the send ring), and 142 and not 141 when all
are full. The simulated card has no doorbell: a notification is a call of `try_transmit`,
which today's drivers answer with one each at most. Measured on 2026-12-30: about 65,000
exits a second at 95,000 packets a second on Hyper-V.
