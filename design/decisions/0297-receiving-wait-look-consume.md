# 0297: Receiving is waiting, looking and consuming, and the window follows who consumes

- Status: proposed
- Date: 2027-01-01
- Phase: 16
- Governs: `libraries/io/async-io/`, `libraries/net/tcp/`, `libraries/net/netstack/`,
  `libraries/security/tls-stream/`, `libraries/net/http/`, `libraries/net/http2/`,
  `libraries/net/quic/`, `libraries/net/http3/`, `libraries/net/postgres/`,
  `platforms/web-host/`, `libraries/io/simulation/`, `hal/linux/uring/`,
  `hal/windows/iocp/`, `hal/windows/rio/`

Every layer, from TCP to the program, receives with the same three operations: wait until
something is there, look at it where it lies, consume it. Consuming opens the protocol's
window, and the window is the only backpressure. The counterpart for writing is 0293 (the
levels) and 0294 (the room). How much of it is built stands in
[the plan](../../plan/adhoc/phase-16-receiving.md).

## Context

The owner, 2027-01-01:

1. "receiving is something that needs an equally clear concept that can be applied
   everywhere."
2. "in TCP, the receive window will dictate how much piles up. QUIC and H2 too. i think we
   rely on those backpressure protocols. i like the idea of a "tell me when new data is
   available" awaitable and a "give me a reference to the data you have available" and a
   "consume"."
3. "i don't know what a realistic receive window is. it should probably be optimized and
   adapt to a mix of RTT, transmit speed, and consumption speed. it may also be reasonable
   for e.g. TLS to do its own buffering outside of Registered I/O buffers, or to parse
   incrementally without needing a full frame available."
4. "the buffers can be returned to the pool when not in use. I wouldn't expect state for an
   idle connection to be too high, then. TCP might keep some buffers around for a bit longer
   for retransmit, but then would return it to the I/O buffer pool, right?"
5. "we should rarely require a full protocol frame to be resident in memory, and certainly
   not one of that size." (2 GB, a PostgreSQL message.)
6. "yes, we would open a column as a stream, i think."

Today there are three shapes: `byte_stream::read(lease)`, whose buffer lies there while it
waits; `io::stream::read()` (0054), which hands a buffer over; and a body's `read()`, which
lends a piece until the next one. None tells its layer what was used, so each opens its
window by a rule of its own. The native TCP holds two rings of 16 KiB for a connection's
whole life, and its window never grows: about 6.5 Mbit/s at a round trip of 20 ms.

## Decision

### The three operations

```cpp
co_await in.wait();            // until something is there, or the end
auto bytes = in.data();        // where it lies; no copy
in.consume(use(bytes));        // done with these: their room goes back, the window opens
```

A parser whose message isn't whole yet:

```cpp
for (;;) {
  const auto bytes = in.data();
  const auto got = parse(bytes);
  if (got.whole) {
    message out = copy_of(got);   // `bytes` ends with the next line
    in.consume(got.size);
    co_return out;
  }
  switch (co_await in.wait(bytes.size())) {   // more than these
  case io::arrival::data: break;
  case io::arrival::ended: co_return bytes.empty() ? nothing_more() : cut_short();
  case io::arrival::full: co_return too_large();
  case io::arrival::canceled: co_return stopped();
  }
}
```

- **1. `wait(beyond = 0)` completes when more than `beyond` unconsumed bytes lie together,**
  so the next `data()` shows more than `beyond`. Where the first bytes lie in two buffers,
  the layer joins them then: a copy only for who asks for more than one piece has. (Were all
  bytes counted, a message across two buffers would complete the wait and show the same
  piece, for ever, without a pause.)
  - This is "new data": the caller says how much it has looked at. The layer remembers
    nothing about looking, so neither mistake is possible in silence: with a hidden mark a
    second whole message that lies behind the first would be waited for, and without one
    half a message would wake its reader without end.
  - It completes at once, without suspending, when the bytes are there.
- **2. It says `data`, `ended`, `full` or `canceled`.** `ended` (`io::end` is a write's):
  the peer has ended its side and no more than `beyond` are left; those can still be
  looked at. `full`: this layer can't hold more than `beyond` together for a reader, so
  waiting would be for ever; it is said at once. A connection that broke throws, as every
  failure does (0096), once no more than `beyond` are left. Canceling is local and loses
  nothing. What is there is told before all else: also after a cancel, an end or a reset.
  A reset that comes after the end leaves the reader that end, since nothing is missing;
  the writing side hears of it. `full` joins nothing.
  - TCP says `full` up to a segment and a step of its scale before the window is full: an
    opening that small is not told (item 4), so a reader who consumed one byte of a full
    window and waits for the next would wait for ever.
- **3. `data()` is the first piece that lies together.** Bytes in several buffers come one
  piece after the other. It stays valid until the reader's next `consume()` or `wait()`,
  **whatever the layer does meanwhile**, also while the reader awaits something else: the
  layer holds that buffer by a count and goes on in another. So a handler that looks and
  then asks a database pins one buffer, and stops nobody.
- **4. `consume(n)` opens the window, and nothing else does.** At most what was there. The
  layer tells the peer at its next turn, not at the reader's next `wait`, so a program
  that consumes and then works for long doesn't leave its sender standing. It tells of an
  opening of two segments or half the window (after RFC 9293 3.8.6.2.2), and of a smaller
  one only with other traffic. TCP, which acknowledges every second segment anyway,
  compares with the window that its last segment said, and tells when it is a segment
  more.
- **5. `take(n)` gives the first `n` away as a lease,** consumed, for who keeps or passes on
  bytes without a copy (a write to a disk). Their memory is then the taker's matter.
- **6. One reader at a time.** What is easier to use stands on top, in the layer whose user
  wants it: a body's `read()` stays, and is `consume` of the last piece, `wait`, `data`. A
  body that a program wants whole is gathered up to the size that it allows.

### Who holds what

- **7. Who waits holds no buffer.** A layer takes one from the pool when bytes come, and
  gives it back when all in it is consumed.
  - io_uring: a receive that selects its buffer when data is there. IOCP: a receive of zero
    bytes. The native stack and the simulator: the card's interrupt is the wait.
  - RIO can't (Windows fails a receive of zero bytes): a small buffer lies there, as it does
    for a quiet connection today (256 bytes), and a large one follows while data flows.
- **8. Half a piece doesn't hold a large buffer.** `wait(beyond)` with `beyond` above zero
  says that bytes stay. The layer that lent them chooses: it receives behind them where its
  system allows that, or moves them to a pooled buffer of their size. Else a stranger who
  sends one byte of a head holds 16 KiB, or a buffer that is registered with the system.
  That stranger's time is what it is today (`head_timeout` and its like): `wait` takes the
  token that ends it.
- **9. A layer holds a frame whole only where it must be checked before use, or where the
  program asks for it whole.** What is lent in the table below goes up as it comes.
- **10. No layer waits for a piece that is larger than the window below it.** Both sides
  would wait for ever. TLS therefore consumes from TCP what has come of a record, into a
  pooled buffer of its own. It hands nothing up before the record's tag is checked.
- **11. HTTP/2 takes a stream's bytes from TLS even if nobody reads that stream,** and holds
  them under the stream's window; else one slow handler stops all. The connection's window
  opens when they are stored, the stream's when they are consumed (as `consume_connection`
  and `consume_stream` do today). If the stream's reader waits, it gets them where they lie.
  When the handler returns or the stream is reset, what was left unread is dropped and its
  buffers go back; later DATA of that stream only opens the connection's window.
- **12. What is held is held dense.** A layer that keeps bytes for a reader who doesn't come
  copies them together; it doesn't keep the card's frame or TLS's buffer for a few bytes.
  So what piles up is at most the window, a few buffers for gaps, and the one that a reader
  looks at.

### The window

- **13. A window is a promise, not a reservation.** It costs memory only when bytes lie
  unread. So every connection can start with 64 KiB, and a fast reader with a large window
  holds little.
- **14. It follows what was consumed in one round trip: twice that.** It grows only while
  the window is what holds the sender back, and the reader keeps up. This is the one
  calculation (Dynamic Right-Sizing, which Linux uses for TCP in its own form), in one
  type without I/O, for TCP, HTTP/2 and QUIC. It answers the owner's three: the round trip
  is its measure of time, what was consumed in it is the smaller of transmit speed and
  consumption speed. Three things that step 1's trial showed:
  - What lay unread when the round trip began doesn't count: it says how fast the reader
    is, not the sender.
  - **What waits behind a missing byte is not unread, and comes on top** of the twice. It
    takes up window by no fault of the reader. An upload at 20 ms on 1 Gbit/s that loses
    1 % and goes on had 29 MB/s when it was taken for unread, 77 when it was left out, and
    has 88 with it on top.
  - A reader that takes everything, but only every ten round trips, is counted for a
    tenth. Else its window grows to all that comes while it sleeps.
- **15. The round trip is measured the same way everywhere:** from the moment an edge was
  offered to the first byte beyond the edge before it. It is never less than the true one,
  and longer when the sender wasn't held back, so the shortest counts. A longer one counts
  only when the sender had used all that it was offered and then stood still for more than
  half of that time, and then at most twice the last. QUIC and TCP take their own
  measurement where it is smaller. HTTP/2 has none of its own and needs no PING for this.
- **16. It shrinks without taking back what was offered** (RFC 9293 3.8.6): the edge stays
  where it is until the reader has used up the difference. It goes down by an eighth when
  a round trip wasn't enough for the reader to get through what lay there at its
  beginning. After a quiet time (a second, and four round trips) the next window is the
  first one again.
- **17. A reader that stops stops its sender,** by the window alone. No limit of ours, and
  none by default (the owner: no limit that nobody configured). A program may set the
  **largest window of a connection**: `INTENT.md` names the receive buffer's size among the
  settings worth having. One number for all connections together is left out, since each
  would have to shrink for the others. A peer that delays its answers looks far away and
  gets a large window; that costs memory only where the program stops reading.
- **18. On Linux and Windows sockets the system does this for TCP,** and we don't set its
  receive buffer. Ours are the native TCP, HTTP/2 and QUIC.

### Reading and writing meet

- **19. "Nothing more to read" is when a layer flushes what it has gathered** (0293: "when it
  has no more callers waiting with bytes"). `wait` shows it: where it would suspend, the
  layer first writes what it owes. Requests that came together are answered together.

### What each protocol holds whole

| Piece | Largest | Must it be whole? |
|---|---|---|
| TLS record | 16 KiB and its tag | yes: checked before use. From TCP it is taken as it comes |
| QUIC packet | a datagram | yes: the same |
| TLS handshake message | the limit of the handshake | yes; gathered, then given back |
| HTTP head, HPACK and QPACK block | `max_head`, `max_header_list_size` | the program sees it whole; its limit is the program's |
| HTTP/2 DATA frame | 16 MiB by the protocol, 16 KiB as we announce | no |
| HTTP/3 DATA frame | no limit | no |
| Body | none | no; whole only where the handler asks, up to what it allows |
| DNS over TCP or TLS | 64 KiB | no record needs it; to be looked at |
| PostgreSQL message | 2 GiB, and taken at once today | **no**: see below |
| memcached value | 1 MiB by default | no; whole only where the program asks |

**A PostgreSQL column is a stream with the same three operations.** A small value stays a
value. Columns come in their order; what was not consumed of one is skipped at the next. An
open column keeps its connection, so a slow visitor holds it: a program that minds loads the
column first.

## Alternatives

- **A hidden mark of what was looked at** (.NET's `AdvanceTo(consumed, examined)`). One of
  two arguments is forgotten or wrong, and the reader hangs or spins. Item 1 asks for the
  same fact where it is used.
- **`read()` that hands a buffer over** (0054, today's `io::stream`). Who keeps the rest of a
  message keeps the whole buffer or copies it, and the layer can't know what was used, so it
  opens its window too early. `take()` keeps what was good in it.
- **The reader brings the buffer** (`byte_stream`). It lies there while nothing comes.
- **A fixed larger window.** 64 KiB for all still limits a distant sender, and no fixed
  number is right for both a neighbour and another continent.
- **A window from a PING's round trip in HTTP/2** (gRPC). Traffic of its own, and peers
  count PINGs as abuse.

## Consequences

- 0054's reading half is superseded once step 6 is done; its writing half stays with 0293.
  `byte_stream::read` goes with its last user; until then an adapter, `io::read_by_lease`,
  makes it of the new operations, so that a stream can be converted before its callers.
- A reader must not keep `data()` across a `wait`. Debug builds overwrite what was consumed.
- The window scale of TCP is chosen at the SYN, for the largest window that may come, not
  for the ring as today. It is also the step in which a window can be told, so the default
  is 10: steps of 1 KiB, and nearly 64 MiB, 3.5 Gbit/s over 150 ms. TCP's largest, 1 GiB,
  has steps of 16 KiB, in which the told edge goes back as the window closes, and is a
  program's choice (`tcp::config::largest_window`).
- The native TCP's receive ring becomes buffers from the pool, in the order of their bytes,
  one for a gap when its data comes.

## The order of the build

Each step stands alone on main, and its "done" is a number or a test.

1. **The window's calculation** as a type without I/O, tried in the simulator with 1, 20 and
   150 ms, with losses, a slow reader, and a peer that delays its ACKs. Done: the speed of an
   upload beside that of a fixed window of 16 KiB and of the best fixed one.
2. **The native TCP's buffers come from the pool,** both directions (`phase-16-copies.md`,
   step A, has the sending half), with step 1's window. No contract changes yet. Done: a
   quiet connection in an image holds neither ring (32 KiB today), and the upload of step 1.
3. **The contract** with its shared suite: simulator, native TCP, io_uring; then IOCP and
   RIO; and the adapter. Done: the suite passes on all of them.
4. **TLS** on it, then **HTTP/1.1**. Done: a kept request costs no more instructions than
   before, and a head that comes byte by byte holds no large buffer.
5. **HTTP/2, QUIC, HTTP/3**, with step 1's window in each.
6. **PostgreSQL** with a column as a stream, memcached, DNS, the clients; the old reads go.

## What is not known

- What io_uring's choice of a buffer at arrival costs inside the kernel. In user space a
  small kept request costs 191 instructions more than today's read into a buffer that lies
  there (1,939 and 1,748 for the server's two operations alone, clang, no HTTP; a GET over
  HTTP/1.1 is 7,385), with the same two system calls. Received by the same contract into
  memory that lies there it is 1,807. A busy connection does not keep its buffer: 132
  instructions don't pay for buffers that nobody uses, and for a timer that takes them
  back from who has fallen quiet.
- After a path has become longer, item 15 notices it only when the window holds less than
  half of the new round trip. Before that the upload can run at half its speed.

Answered by step 2: a list of buffers in place of the native TCP's ring costs 209
instructions of 22,091 for a kept GET over HTTP/1.1, server, client and wire (0.9 %),
since a waiting reader gets its bytes without a buffer;
`libraries/net/tcp/tests/README.md` has the uploads over our TCP (`tcp_upload_trial`).

Answered by step 1 (`io::receive_window`, 44 bytes; the tables are in
`libraries/io/async-io/tests/README.md`; a model of a sender, not our TCP):

- **How well item 15 measures when the sender pauses by itself.** A sender that fills a
  window now and then (100 KB and more at once) is measured at 1.0 to 1.7 times the true
  round trip. One that writes 10 KB and pauses is measured 5 to 27 times too long, and its
  window stayed below 200 KB all the same: what is consumed in that time is little too. So
  the error costs a promise of up to three first windows, and no PING is needed.
  The one case outside: 64 KiB take 5 ms on 100 Mbit/s, so at 1 ms even a steady sender
  is measured at 5 times, and its window is 127 KB.
