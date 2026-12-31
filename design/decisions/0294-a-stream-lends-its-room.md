# 0294: A stream lends its room, for the length of a call

- Status: proposed
- Date: 2026-12-31
- Phase: 16
- Governs: `libraries/io/async-io/`, `libraries/io/simulation/`,
  `libraries/security/tls/`, `libraries/security/tls-stream/`, `libraries/net/tcp/`,
  `libraries/net/netstack/`, `libraries/net/network/`, `libraries/net/http/`,
  `libraries/net/http2/`, `libraries/net/http3/`, `libraries/net/quic/`,
  `libraries/net/web-server/`

Nothing of this is built. **[R]**: read in the code at 5db85bdaa. **[M]**: measured by a
small program that day. **[?]**: to be counted. It builds on 0293's levels.

## Context

The owner, 2026-12-31, in this order:

1. "I think we should have a test of HTTP/2: multiple streams active, all making small
   writes. What I'd expect is somewhat complex: the TLS layer sits on TCP. the TLS layer
   will know the maximum payload it can fit in one packet. the H2 layer sits on TLS. the
   H2 layer will know the ideal minimum payload the TLS layer wants in order to completely
   fill a TCP packet. Do you see what I'm getting at? I'd expect our concepts to handle
   much of this in a generic way for streams."
2. "And the H2 layer would ideally expose ideal minimum to the response writer. The H2
   layer would use flushing to coalesce for it's lower layer."
3. "I also wonder if we should have something like System.IO.Pipelines: thr upper layer
   doesn't hand the lower layer a buffer to write, but instead the lower layer will hand
   the upper layer a buffer with this info embedded in it."
4. "This design makes lost packets easier doesn't it? It puts the TCP layer in control of
   its buffers, it can hold them as long as it needs in order to satisfy the protocol, and
   then reuse them."

### Where the bytes of a body are copied today [R]

`x` is one copy by our code. The program's own write into the response buffer
(`handler.hpp:408`; JSON writes there directly) is the first in every row.

| Copy | Where | h1 | h1 TLS | h2 | h2 TLS | h3 |
|---|---|---|---|---|---|---|
| Into the response buffer | `handler.hpp:408`, http2 `server_stream.hpp:189` | x | x | x | x | x |
| Into HTTP/2's output, behind a frame header | `connection_send.cpp:266` | | | x | x | |
| Into TLS's plain buffer | `stream_state.hpp:151` | | x | | x | |
| Into TLS's queue, where it is sealed in place | `record.hpp:177` | | x | | x | |
| Into HTTP/3's queue | `response.cpp:242` | | | | | x |
| Into the QUIC stream's ring | `buffers.cpp:35` | | | | | x |
| Into the datagram, where it is sealed in place | `send.cpp:472`, `:321` | | | | | x |
| **On Linux, IOCP: ours** | then the kernel's | **1** | **3** | **2** | **4** | **4** |
| Into TCP's send ring | `tcp.cpp:271` | x* | x | x | x | |
| Into the card's frame | `stack_tcp.cpp:436`, `stack_udp.cpp:113` | x | x | x | x | x |
| **On the native stack** | then the host's | **3*** | **5** | **4** | **6** | **5** |

- *Plain HTTP/1.1 gives its buffer away (`io::send_owned`). One longer than a segment is
  lent to TCP until it is acknowledged, at most 8 at a time (`send_buffer.hpp:50`), so it
  has 2 copies. A shorter one is copied, to have its buffer back (`tcp.hpp:683`).
- After a partial write TLS moves what is left to the front of its buffers
  (`stream_state.hpp:409`, `:452`): big answers pay that for part of their bytes.
- virtio and NetVSC send from the frame's memory (`net_impl.hpp:230`,
  `netvsc_lane_impl.hpp:102`): no copy of ours.
- io_uring hands the kernel an address; nothing of ours is registered for sending. Its
  zero-copy send exists for owned writes and is off (`ring.cpp:556`). IOCP: one `WSASend`.
- RIO copies what isn't in its registered pool (`stream.cpp:273`); no web server uses it.
- Bytes that exist already and are forwarded (a cached file) leave out the first row.

### What a quiet connection holds [R]

| | Held while it waits |
|---|---|
| Native TCP | 16 KiB to receive (the UEFI host 128) and **16 KiB to send**, from its first moment to its last (`stack_tcp.cpp:56`): with 10,000 connections 156 MiB for sending alone |
| TLS | a block of 64 KiB; for sending 4,096 plain and 16,645 sealed (`https.hpp:211`). Only touched pages count on Linux |
| HTTP/1.1, HTTP/2 | the receive buffer. HTTP/2 gives its output back while it reads (`server_impl.hpp:261`); a response buffer lives as long as its request |
| QUIC | no ring once all is acknowledged (`on_demand.cpp:123`) |

### What the copies cost [M]

Copies and AES-128-GCM alone, no TCP and no coroutine: Ryzen 9 5950X, GCC 14, cycles of
the time-stamp counter, on a busy computer, two runs that agree within 11 %. "Today" is
the last four rows of HTTP/2 over TLS above. "Lent" writes from the response buffer into
TCP's ring, seals there, and copies into the frame: **the shape of step 4, three copies
fewer.** Step 3 alone saves less.

| | Today | Lent |
|---|---|---|
| 200 bytes, one connection | 1,122 | 1,020 |
| 4 KiB, one connection | 10,574 to 10,676 | 10,132 |
| 200 KiB, one connection, in a ring that holds a whole record (ours doesn't) | about 529,000 | 495,000 to 497,000 |
| 200 bytes, 8,192 connections by turns | 1,936 to 1,981 | 1,488 to 1,652 |
| 1,400 bytes, 8,192 connections by turns | 6,078 to 6,280 | 4,713 to 4,764 |

**So the copies are not the reason by themselves.** Where all is in the cache, lending
saves 4 to 9 % of this work. It counts where each connection's own buffers have left the
cache: 300 to 500 cycles for a small answer, some 1,400 for a full packet. What share of a
whole answer that is, isn't known [?]. Warm buffers may win much of it (steps 1 and 2).

### What others do

| | What decides something here |
|---|---|
| [System.IO.Pipelines](https://learn.microsoft.com/en-us/dotnet/standard/io/pipelines) | `GetMemory(least)`, `Advance(n)`, any number of times, then `FlushAsync`. The memory may be held over an `await`, and the page lists ways to go wrong: writing after `Advance`, asking during a flush, completing with bytes left. Nothing says what fills a packet |
| [Kestrel's HTTP/2](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http2/Http2OutputProducer.cs) | a pipe **for each stream**. One reader [copies](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http2/Http2FrameWriter.cs) the ready streams' bytes behind a frame header into the connection's pipe. A handler never gets the connection's memory |
| [Kestrel's HTTP/1.1](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http/Http1OutputProducer.cs) | one answer at a time, so once it has begun a handler **does** get the connection's own memory, with room left for a chunk's size |
| [nghttp2](https://nghttp2.org/documentation/types.html) | the library calls the program with a buffer and a length: a loan for the length of a call. For bytes that exist already there is a second way (`NO_COPY`) |
| [MsQuic](https://github.com/microsoft/msquic/blob/main/docs/Streams.md) | copies by default; without that it keeps the program's buffers until the acknowledgment, and tells how much to keep under way |

Not checked: hyper's and Netty's HTTP/2 output, and when Windows gives a sent buffer back.

## Alternatives

| | A. The stream only says what fills a packet | B. A loan that its holder keeps, over an await too | C. A loan for the length of a call |
|---|---|---|---|
| Copies, HTTP/2 over TLS, native | 6 | 2 or 3 | 3 |
| Who can hold up a connection | nobody | with several streams, a handler that awaits with a loan | nobody: nothing else runs |
| The stream dies meanwhile | can't be | **a file read into the lent memory is still written by the kernel**, after the ring went to another connection | can't be |
| Cost where unused | nothing | a count in each stream | one bit (item 4) |

- **A** is the owner's first two sentences, and with 0293 TCP fills its packets already:
  in our stack the numbers save no segment beyond 0293's goals. They serve who decides how
  much to gather, and a socket that can't hold. So A is a part of C (item 3).
- **B** on a shared connection lets one slow handler stop all behind it. **With one
  writer** (HTTP/1.1, raw TLS) it stalls nobody and could be made safe: a count keeps the
  ring until the last operation on it has ended. It would save one copy of a file. Refused
  on cost: that count, and a second way to write a handler that HTTP/2 couldn't offer.

**Room for each HTTP/2 stream:** who has it?

| | Copies less | Memory of a quiet connection | A slow handler | Order and windows |
|---|---|---|---|---|
| The connection's room, until the handler suspends | 1 more | none | harms nobody | whoever writes first goes first, not RFC 9218's priority; a second sender in the connection |
| A place reserved in the connection's room | 1 more | the room, held | **stops every stream behind it**: neither the record nor TCP can go past the gap | the window is taken before the bytes exist |
| **The stream's own buffer from the pool, as today** | 0 | none | harms nobody | decided when the frame is made |

The last is taken. The copy that remains also puts streams into one packet.

## Decision

- **1. An optional part of a stream, `io::lends`,** beside `owned_write_stream` and
  `gather_write_stream`. A stream without it is as good a stream.

```cpp
struct packets { std::size_t first, each; };       // 0, 0: not known
struct room { std::span<std::byte> bytes; packets fill; };
struct filled { std::size_t bytes = 0; write_mode mode = io::write; };

io::outcome<bool> s.fill(std::size_t least, F give);  // F: filled(room). false: no room now
co_await s.room_for(least, stop);                     // until `least` bytes are free
packets s.next_packets() const noexcept;
std::size_t s.most_room() const noexcept;             // the largest `least`; above it: panic
```

- **2. `fill` calls `give` at most once, before it returns,** with one piece of `least`
  bytes or more. What `give` says it wrote, from the front, is written with that level, as
  by `write`. Zero bytes are an empty write. A piece that doesn't fit: `give` returns 0,
  and the caller asks again with a larger `least`.
- **3. The packets are a hint.** `first` bytes fill the packet that is begun, `each` more
  fill one further. Each layer takes off its own: TLS 22 for the record (5 in front, 17
  behind), HTTP/2 9 for a frame. Where what is left of a packet is no more than that,
  `first` is counted to the end of the next one, so it is 0 only where `each` is. Nobody's
  correctness rests on them. Systems' sockets say 0 until somebody needs more.
- **4. A loan can't outlive the call, so most of its hazards don't exist.** A coroutine
  returns a task and doesn't compile as `give`. While it runs nothing else does.

| | What happens |
|---|---|
| Given back in part, or not at all | only what `give` returned is sent. It writes nothing past that; the simulated stream checks it |
| `give` throws | nothing is taken; TLS first wipes the room and keeps what it had gathered; then the exception goes on |
| More bytes than the room | panics |
| `give` calls the stream: `fill`, `write`, `read`, `shutdown_write`, `close`, `abort`, `update_key`, `set_nodelay`, a move, the destructor | panics, in release too: one bit, tested by each. It catches a coroutine that `give` resumed as well |
| `fill` while a write of the stream is suspended | panics: `fill` is a write, and there is one at a time |
| `give` keeps the span | the one hole, as with every span. The simulated stream overwrites its room after the call |
| The connection ended, or was shut down | throws as `write` does; `give` isn't called |
| Memory is refused | `no_buffer_space` at once (0124), never `false`: nothing would wake who waits |
| A slow peer holds it all | `false` |

- **5. The ring's end.** Room is one piece, and a ring wraps. When the rest up to its end
  is shorter than `least` but the free bytes together aren't, the stream lends **a block
  of the rings' pool for this call**, and copies what came back over the end. The block is
  back before `fill` returns, so no connection holds one. An empty send ring begins again
  at its front (the receive ring must not: later bytes may lie there). Two pieces
  won't do, as a record is sealed in one. Skipping the rest leaves a gap that the path of
  each segment has to know. Falling back to `write` is a second path in every user.
- **6. `room_for` waits only for what will come.** With item 5 `false` means one thing:
  too few bytes are free, so some are unacknowledged or unsent. **It lets go of a promise
  (`more`) before it suspends;** else the held tail could be all there is, and no
  acknowledgment would come. 0293's rule that a writer never waits for its own promise
  covers a full ring only. `least` is at most `most_room()`, which is free when all is
  acknowledged. A window of zero is probed as today, and the caller's time-out bounds it.
- **7. What must live over an await is a lease.** To read a file straight into an answer,
  `out.buffer()` gives a buffer of the response's own pool, with room for framing around
  it **and the packets' numbers in it**, so that who reads can fill whole packets.
- **8. How it fits the one I/O concept (`INTENT.md`).** All platforms have memory that
  they send best: TCP's ring, a registered region, or none. `buffers()` names it for bytes
  that are held; `fill` lends it for bytes that are made now. No system's socket lends;
  there TLS lends its queue. The three that pass the contract suite are our TCP (IPv4 and
  IPv6), TLS (over our TCP and over one that doesn't lend) and the simulated stream.

### The layer that must keep the bytes owns them

- **9. TCP** keeps the sealed bytes in its ring where they were made, sends a lost segment
  again from there, and lends the memory anew after the acknowledgment. That a lost packet
  finds its bytes in the ring is so today; new is that they get there without a detour,
  and that nobody above owes them anything:

| | Who keeps the bytes until the acknowledgment | What the caller must know |
|---|---|---|
| `write(lease)` | TCP, a copy | the lease is back when the write ends |
| `write_owned`, `io::stream`'s borrowed write (0119) | the caller's memory, in TCP's queue | don't touch it until then; 8 at a time |
| `fill` | TCP, the only one there is | nothing |

  **A slow peer is back-pressure by itself:** what it hasn't acknowledged isn't free, so
  there is no room to lend, and the layer above stops making bytes.
- **10. The last copy, ring to frame, stays.** A card reads the memory after
  `try_transmit` returned. If it read the ring, an acknowledgment of the first sending
  could free bytes that a second sending still has in the card's queue. That needs a count
  for each range and scattered sending in three drivers: another record.
- **11. QUIC: the sentence holds, for other bytes.** A lost frame goes in a new packet
  with a new number, sealed anew, so what is kept is the **plain** bytes, in the stream's
  ring. A pass copies them into the datagram and seals there. That one copy is no waste,
  for the plain bytes must survive the sealing. So the ring is what QUIC can lend, **to
  each stream its own**, and a datagram's memory is what a UDP socket can lend to QUIC.
- **12. A system's socket: it doesn't hold.** The kernel keeps its own copy. With
  zero-copy sending it gives ours back only by a later notice, and that pays [over about
  10 KB](https://docs.kernel.org/networking/msg_zerocopy.html). Over RIO, TLS's queue
  would come from the registered pool, which saves its copy.

### Each layer

- **13. TLS lends the inside of one record** and seals it in place. Its rules:

| | Rule | Else |
|---|---|---|
| Where | in TCP's ring only while its own queue is empty, no write of it is under way, and no alert, close or KeyUpdate waits. Else in the queue, behind what is there | records are numbered as they are sealed, by the reading side too (`stream_state.hpp:269`): one that overtakes ends the connection |
| KeyUpdate | a due one is settled **before** the loan: it goes to the queue, and so does this record | `write()` would put it over the caller's bytes (`connection.hpp:457`), after 11.86 million records, where no test comes by itself |
| Size | at most `max_content()`, the peer's `record_size_limit`; 24 bytes more stay free for a close_notify, as `end` is known only afterwards | |
| Gathered bytes (`more`) | copied to the front of the room if `least` still fits behind them, else a record of their own first. They stay in the plain buffer until the seal succeeded | a throwing `give` would lose them |
| The seal fails | nothing is committed, the room is wiped, the stream is broken for good, as `fill_queue` does today | HTTP/2 has counted its windows already |
| Its hooks (`sealed`, `written`) | are told of records in the ring too | `web-host`'s marks would miss them |

  So `tls::connection` gets a function of its own for this, beside `write()`. TCP's ring
  grows only after the seal: plain bytes can't be sent, and a number is never used twice.
- **14. HTTP/2 fills once a turn:** first what is left of its output (heads, control
  frames), then DATA of the most urgent streams, straight from their buffers. Lengths,
  windows and priority are known then. Full: `more`, and again. Dry: `write`; a flush of
  0293's step 7: `flush`. **A header block that the room's end cuts is finished from the
  output before any DATA or an inline flush.** `least` is the next frame, or `each` if
  that is less, so a short urgent frame never waits for a packet's room. Its `give` is
  `noexcept`: it changes windows as it goes. We send no padding.
- **15. HTTP/1.1 changes nothing:** a chunk's size already goes in front of the buffer
  (`frame_chunk`), and TLS's `write` uses the loan itself.
- **16. Bytes that exist already keep the borrowed write,** or `write_owned`, for what is
  longer than a segment. Under TLS a loan costs no copy more: sealing moves them anyway.
- **17. Our TCP takes its send ring at the first byte, and gives it back** when all is
  acknowledged, as QUIC does. Quiet connections hold none, and small answers find a warm
  one. What changes with it:
  - A refusal moves from the SYN to the first write, which ends with `no_buffer_space`: a
    peer sees its connection reset, not unanswered. The count of rings refused is in the
    stack's statistics.
  - Three places take the ring's size as 0 without one and must take the configured size:
    `copies_owned` (`tcp.hpp:683`), a writer's `await_ready` (`stack_streams.cpp:287`: it
    would wait with no wake), and `stays()` of 0293's step 3.
- **18. A handler has no `fill`.** A writer of JSON or a template doesn't know its size,
  and can't be asked to begin again. It gets **a sink over the response's own buffers**,
  which takes a further one from the pool when a piece is longer, as `response::write`
  does today. A sink that was refused a buffer stays refused, and the next
  `co_await out.write` says so.

```cpp
// A handler: thinks of no packets, and may ask.
void operator()(const http::request&, http::response& to) { to.write("hello"); }

// Who writes JSON, a template, a picture: a piece of any length.
auto page = out.sink();
json::writer text(page);
while (auto row = co_await rows.next()) {
  json::write(text, *row);
  if (page.size() >= out.next_packets().first)
    co_await out.write(page, io::more);
}

// A file, read where it is sent from. `piece.fill` says what fills the packets.
auto piece = co_await out.buffer();
co_await file.read(piece.bytes);
co_await out.write(std::move(piece));

// A protocol over a stream: HTTP/2 over TLS or TCP, whichever it is.
for (;;) {
  const auto took = below.fill(least, [&](io::room to) noexcept -> io::filled {
    const std::size_t n = frames_into(to.bytes);
    return {n, next_stream() != 0 ? io::more : io::write};
  });
  if (!took)
    co_return false;                              // no memory: this connection ends
  if (*took)
    break;
  co_await below.room_for(least, stop);
}
```

- **19. Type-erased:** the tree has no such stream; one would take `give` as two pointers.
- **20. Reading** has the thought already: `io::stream`'s `read` gives the buffer that the
  bytes arrived in, as a lease that may be kept. TLS opens a record in place, then copies
  it out (`stream_state.hpp:102`); a loan for a call would save that. Not part of this.

### Copies then, on the native stack

| After step | h1 TLS | h2 | h2 TLS | h3 | On Linux: h1 TLS, h2 TLS |
|---|---|---|---|---|---|
| Today | 5 | 4 | 6 | 5 | 3, 4 |
| 2: TLS seals from the caller's bytes | 4 | 4 | 5 | 5 | 2, 3 |
| 3: TLS's `write` seals in TCP's ring | 3 | 4 | 4 | 5 | |
| 4: HTTP/2 fills | 3 | 3 | **3** | 5 | 2, 2 |
| 4 without 3 | 4 | 4 | 4 | 5 | 2, 2 |
| 6: HTTP/3 writes to the ring, QUIC into the frame | | | | 3 | |

**A big answer is the weak place.** A longest record is 16,406 bytes sealed and our ring
has 16,384; two don't fit 32 KiB either (32,812). In step 3 TLS takes the ring only for a
write that fits its free bytes whole, so big answers go as after step 2. In step 4 they
save HTTP/2's copy, and it is measured, **with a real delay to the peer**, whether shorter
records in the ring or whole ones in TLS's queue are better: with too large a `least` only
about one record would go for each round trip.

## Steps, and what judges them

Each is merged alone, after 0293's step 3, and measured against the one before it.

| Step | Files | Judged by |
|---|---|---|
| 0. The baseline: one answer of 200 bytes, 8 streams with small writes, and 200 KiB, through a `net::machine` | a benchmark in `libraries/net/web-server/`; `insn.py --by-function`; frames, records and segments are in `web_server_units_test` | it gives the share of copies, coroutines and timers, and how far runs differ. **Then the marks of steps 2 to 4 are set** |
| 1. TCP's send ring on demand (item 17) | `tcp`, `netstack` | memory of 10,000 quiet connections; a small answer's cycles not worse; the three places and the refusal, each a test |
| 2. TLS without a loan: it seals from the caller's lease when nothing is gathered; its queue and plain buffer come from a warm pool while they hold something | `tls`, `tls-stream`, `web-host` | cycles on 1, 128 and 8,192 connections, on Linux too; memory of a quiet one. Its block stays 64 KiB unless the receive buffers (33,029 bytes) shrink by 261 |
| 3. Our TCP lends, and TLS's `write` seals there | `async-io`, the simulated stream, `tcp`, `netstack` (`tcp6_stream` is a class of its own), `network` (`counted_stream` must pass `fill` on), `tls`, `tls-stream` | its mark, on 8,192 connections. **A `static_assert` in each composition that its stream lends, and a count of records sealed in the ring**, without which a miss means nothing. Records and segments the same. `footprint.py diff` +0 for an image without TLS, item 4's bit included |
| 4. HTTP/2 fills, over TLS and over TCP | `http2`, `tls-stream`; `next_packets` | its own mark, for 8 streams; P50 of one connection at a low rate not worse; the twins with small windows and lost frames |
| 5. The response's `sink`, `buffer()` and numbers | `http`, `http2`, `http3`: one shape | a user in the tree: JSON rows as a stream, a file |
| 6. HTTP/3 and the UDP frame | `http3`, `quic`, `netstack`'s UDP | datagrams the same, cycles fewer |

**The mark:** written into this record after step 0 and before the step's code. It is the
smallest saving in cycles of a whole answer that is worth the part of a concept, with the
number of pairs, old and new by turns, that shows it at 95 % confidence. The interval's
lower end has to reach it.

**A miss refuses what was tested, and no more:**

| Missed | Taken out | What becomes of the rest |
|---|---|---|
| 1 or 2 | that step | the next is judged against what is left |
| 3 | TCP's `fill` | **step 4 goes on over TLS's queue**, which lends without TCP: 4 copies native, 2 on Linux. HTTP/2 over plain TCP stays as it is |
| 4 | HTTP/2's `fill`; and `io::lends`, if step 3 missed too | the numbers of item 3 and step 5 stay: they need no loan |

Tests, beside the contract suite's rows for item 4: a loan at every offset of the ring; a
held tail, then `room_for`; a KeyUpdate due at a fill, and one answered before it; a
failed seal; a part given back; a throwing `give` with bytes gathered; a header block cut
by the room; a segment lost after its neighbor's room was lent again; a peer that
acknowledges nothing, so that `fill` says `false` and nothing grows; refused memory; item
3's numbers for each length of what is held.

## Consequences

- Step 3 saves the pump's coroutine for a write that finds room, and no more: TLS's
  `write` stays a coroutine, and HTTP/2's flush arms its time-out. Step 4 needs neither,
  unless it has to wait.
- `write`, `read`, `close` and a move of our TCP stream test one bit more, in every image.

## What is not known

| Question | Measurement |
|---|---|
| What share of a whole small answer are the copies, coroutines and timers? | step 0 |
| How much of the gain do warm buffers bring without lending? | steps 1 and 2 |
| What is best for a big answer? | step 4: 200 KiB, rings of 16 and 32 KiB, with a delay |
| When does Windows give back what RIO sent: when taken, or acknowledged? | a send to a peer that acknowledges late |

## Evidence

Two programs of 2026-12-31 (not kept in the tree) gave the table of cycles; the load
average was 10 to 14, and in one run some rows that aren't quoted here were up to ten
times too high, so small differences mean nothing. A third compiled items 1 to 4 with GCC
14 and Clang 20, with stand-ins for TCP and TLS and a `fill` that returned a plain `bool`:
over a TCP that holds 0, 100, 1,430 or 1,447 bytes a loan ends with a full segment each
time, a throwing `give` leaves the stream as it was, and a coroutine isn't accepted.
Nothing else of the decision has been compiled.
