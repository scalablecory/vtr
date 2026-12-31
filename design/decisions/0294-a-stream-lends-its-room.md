# 0294: Who writes gets a room, writes slices of it in any order, and each layer takes pieces

- Status: proposed
- Date: 2026-12-31
- Phase: 16
- Governs: `libraries/core/buffer/`, `libraries/io/async-io/`, `libraries/io/simulation/`,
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
5. "I wonder if there is an awaitable get-send-buffer operation. Once the caller has the
   buffer it can fill and commit it synchronously."
6. "A middle buffer may be needed"
7. "The lower layer could lend a buffer and let the caller write chunks of it out of
   order. That enables concurrent buffer filling."
8. "The strat I imagined was: `buf=send_room(); write(buf.slice(...), more);
   write(buf.slice(...), flush); buf.consume(...);` The slices can be filled independently.
   The first write can be later in the buffer, it will go out first."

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
the last four rows of HTTP/2 over TLS above; "three fewer" copies from the response buffer
into TCP's ring, seals there, and copies into the frame, as after step 4 below.

| | Today | Three fewer |
|---|---|---|
| 200 bytes, one connection | 1,122 | 1,020 |
| 4 KiB, one connection | 10,574 to 10,676 | 10,132 |
| 200 KiB, one connection, in a ring that holds a whole record (ours doesn't) | about 529,000 | 495,000 to 497,000 |
| 200 bytes, 8,192 connections by turns | 1,936 to 1,981 | 1,488 to 1,652 |
| 1,400 bytes, 8,192 connections by turns | 6,078 to 6,280 | 4,713 to 4,764 |

**So the copies are not the reason by themselves.** Where all is in the cache they are 4
to 9 % of this work. They count where each connection's own buffers have left the cache:
300 to 500 cycles for a small answer, some 1,400 for a full packet. What share of a whole
answer that is, isn't known [?]. Warm buffers may win much of it (steps 1 and 2).

### Sealing from one memory into another [M]

Both our ciphers can (`concepts.hpp:32`: in place, or apart), and write the tag over the
sealed bytes in a second pass. TLS's `seal` moves the bytes first, since the record's type
stands behind them in one piece (`record.hpp:177`). A small program sealed from pieces
into another memory, by our own key stream and tag, with the seams put together in the
output. The least of 4,000 runs, the third of three series, in cycles:

| | Copied to the record, sealed there | Sealed apart | Already there |
|---|---|---|---|
| GCM, 200 bytes | 986 | 1,020 | 952 |
| GCM, 1,417 bytes | 3,706 | 3,706 | 3,638 |
| GCM, 16,383 bytes | 37,570 | 37,196 | 37,026 |
| GCM, 8 pieces of 209 | **4,386** | **5,814** | 4,250 |
| ChaCha20-Poly1305, 8 pieces of 209 | 13,838 | 14,654 | 13,736 |

**A copy straight into the record's place costs up to 4 %; sealing apart gives back 1 % at
best,** and costs a third more with small pieces, as each seam breaks the wide loop. So
the pass without a copy is possible, and not worth a change of `crypto`.

### What others do

| | What decides something here |
|---|---|
| [System.IO.Pipelines](https://learn.microsoft.com/en-us/dotnet/standard/io/pipelines) | `GetMemory(least)`, `Advance(n)`, any number of times, then `FlushAsync`. The memory may be held over an `await`, and the page lists ways to go wrong: writing after `Advance`, asking during a flush, completing with bytes left. One place at a time, and nothing says what fills a packet |
| [Kestrel's HTTP/2](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http2/Http2OutputProducer.cs) | a pipe **for each stream**: a middle buffer. One reader [copies](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http2/Http2FrameWriter.cs) the ready streams' bytes behind a frame header into the connection's pipe |
| [Kestrel's HTTP/1.1](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http/Http1OutputProducer.cs) | one answer at a time, so once it has begun a handler does get the connection's own memory |
| [nghttp2](https://nghttp2.org/documentation/types.html) | the library calls the program with a buffer and a length. For bytes that exist already there is a second way (`NO_COPY`) |
| [MsQuic](https://github.com/microsoft/msquic/blob/main/docs/Streams.md) | copies by default; without that it keeps the program's buffers until the acknowledgment |
| hyper, Netty | not checked |

## Alternatives

| | A. Only say what fills a packet | B. A room in TCP's ring or a record, by a callback | C. The same room, awaited, then filled and committed | **D. A room in a middle buffer; the layers below take pieces** |
|---|---|---|---|---|
| Copies, HTTP/2 over TLS: native, on Linux | 6, 4 | 3, 2 | 3, 2 | **3, 2** (sealed apart 2, 1: not worth it, above) |
| Held over an await | | doesn't compile | breaks: the reading side's KeyUpdate would be sealed over it, TLS's queue moves, the ring goes to another connection | **harmless** |
| What finds that | | the compiler | one comparison for each `poll()` of our stack, in release; over a system's socket only a collision. clang-tidy's `misc-coroutine-hostile-raii` too | nothing has to |
| Several at once, in any order | | no | no: a gap in the ring or in a record stops all | **yes** |
| Plain bytes in TCP's memory while user code runs, the ring's end, a wait for room there | | a rule for each | the same, and a room that may be gone between wake-up and resumption | don't arise |

- **A** is the owner's first two sentences, and a part of D (item 6).
- **B** makes most mistakes impossible, but reads badly. **C** is the fifth sentence taken
  at the connection: it reads well, and buys that with checks at run time.
- **D is C's shape where the sixth and seventh sentences put it,** with as many copies as
  B and C: the layer below makes the last one by itself, inside one call. The buffer is
  the response's own: in one for the connection the slowest stream would hold the memory
  of all.

**What sets the order in D.** First it was the taking of a room. By the owner's eighth
sentence it is the write, and that is chosen:

| | A room is a place in the body, `commit` fills it | **A slice gets its place when it is written** |
|---|---|---|
| A head made after what it heads | a room of its own for it, taken first | **two slices, written in the other order** |
| A part of unknown size, with others behind it | not solved | **no question: it is written when it is ready** |
| A room dropped, or a part of it unused | a hole in the body: the response fails | **no hole can be** |
| Who takes more rooms than there are, and fills none | waits for itself | **can't wait for itself** (item 5) |
| Parts of a file that arrive in any order | **the response sorts them** | the program does: 5 lines, below |
| A write forgotten | **the response fails** | the body is shorter. Only a declared length finds it |
| HTTP/2's frame header | **in front of the bytes, one piece** | a piece of its own, from the connection's memory |

The first shape does the last three better, and none is a reason to have both.

## Decision

- **1. Who writes gets a room, and writes slices of it.** The same in HTTP/1.1, HTTP/2 and
  HTTP/3, compiled as the owner wrote it but for `co_await`, `out.` and `io::`:

```cpp
auto buf = co_await out.send_room();   // a buffer; send_room(32): a room for 32 at least
if (!buf)
  co_return;                           // no memory, or the response has ended
fill(buf.slice(6, 6), "first ");
fill(buf.slice(0, 6), "second");
out.write(buf.slice(6, 6), io::more);
out.write(buf.slice(0, 6), io::flush); // the peer reads "first second"
buf.consume(12);

// JSON, a template: text of any length, over as many buffers as it takes.
json::basic_writer<response::sink> w(out.text());

// A file: three slices of one buffer, read at once. Each part ends in done(i, its slice).
const auto got = co_await from.read(at, into.lease()); // the read owns that slice meanwhile
to.done(i, into.first(got.buffer.size()));
void in_order::done(std::size_t i, response::piece p) {
  there[i] = std::move(p);
  for (; next < 3 && there[next]; ++next)
    out.write(*there[next]);
}
```

- **2. `write(slice, mode)` never waits, and isn't awaited.** The slice takes its place in
  the body **at the call**, as 0119 item 2 has it for `io::stream`. So one task fills the
  second slice while the first is on its way, and calls without an await between them stay
  together, whoever else writes to the response. It is false when the response has ended.
  `more` is the default, as for a response's other writes. Slices that touch become one
  piece. `co_await out.flush()` still waits until the layer below has all.
- **3. `consume(n)` means "I won't touch the first n any more".** The next slice counts
  from behind them. It doesn't mean that the memory is free: that is known only to who
  sends, so it is counted (item 4). Nobody has to call it: without it, slices go on
  counting from the room's front. What lies behind the furthest slice goes to the next
  small `send_room`, while something is on its way.
- **4. Who holds the bytes: a count in the buffer.** `vtr::share()` puts one into a
  lease's own headroom, and `local_slice` counts (`buffer/shared.hpp`, used by nothing but
  examples yet). The room, each slice, each entry of the response's list and each write
  below hold one; the last gives the buffer back. For TLS that is when the record is
  sealed, on a system's socket when the write is complete, and for a slice lent to our TCP
  the acknowledgment. **New are** the room, which may still write where the slices of
  `share()` may not; `lease()`, a lease of one slice; the list; and the wait. `vtr::lease`
  doesn't change. It may also answer 0119 item 4, which left parts to receive into open.
- **5. `send_room` waits only for what is on its way:** while 16 KiB or more of this
  response are written and not sent. **Rooms in hand don't count.** So a writer can't wait
  for itself, nor for another writer; who hoards rooms gets "no memory" from the pool, at
  once (0124). Two writers of one response each go on as if alone, and share the wait.

| What a program does | What happens |
|---|---|
| Holds a room or a slice over an await | nothing: the memory is counted, also when the stream ends meanwhile |
| Consumes, or lets go of the room, before the bytes are sent | nothing: that is the ordinary way |
| Writes a slice twice, or two that overlap | the bytes go twice |
| Never writes a slice, or drops the room, by an exception too | those bytes aren't sent. An exception that leaves the handler fails the response, as today; **a write that was forgotten makes a shorter body**, which only a declared length finds (`finish()` resets the stream then) |
| Fills a slice again after its write | **the peer may get either text, and nothing stops it in release.** It harms that body alone: TLS seals its own copy. A debug build sums a slice at its write and compares when it is sent. `consume` right after the write takes the bytes out of reach of `slice` |
| Slices or consumes past the end | panics, in release too |
| Writes after a reset, or after the client left | false; the list lets go of its slices at once, a write or a read under way when it ends. Who waits is woken, and told |
| Keeps a room longer than the response | not allowed, as with `out` itself: a count, asserted when the response ends. A slice may be kept |

- **6. The packets' numbers.** Each stream answers `next_packets()`: `first` bytes fill
  the packet that is begun, `each` more fill one further. TLS takes off 22 for its record,
  HTTP/2 9 for a frame; where no more is left, `first` goes to the end of the next packet.
  **`buf.fill()` gives them to the writer, less what this response has written and not
  sent,** so it is right again after each slice. They are a hint: the segment size falls,
  others fill the packet. 0, 0 is "not known", as over a system's socket.
- **7. Each layer below takes pieces,** by `write_gather`, which our TCP, io_uring, IOCP
  and the simulated stream have already. TLS gets it: it takes the pieces' bytes into one
  record and is done with them, so it needs no coroutine and no time-out unless its queue
  is full.
- **8. HTTP/2 hands on the written slices themselves,** a stream's in the order of its
  writes, the streams by RFC 9218's priority. A frame takes as many slices of its stream
  as there are; its header is a piece of its own, in the connection's memory, with the
  heads and control frames. The windows are debited when the frame is made. **It holds the
  slices until the write is complete,** also when the stream is reset meanwhile. A header
  block that was cut is finished before any DATA. TLS takes any number of pieces, since it
  is done with them inside the call; a gather table has 8, and further ones go with
  `more`. HTTP/1.1's chunk size and line end are pieces in the same way.
  - **Somebody has to send what nobody awaits.** In HTTP/2 and HTTP/3 the connection does.
    In HTTP/1.1 the handler's own `write` sends today, so a response that uses rooms gets
    a send pass: a frame that the write begins (inline, for `flush`), one at a time, gone
    with the last entry, and awaited by `finish()` and the connection's end.
- **9. TLS makes the record in TCP's ring** when its own queue is empty and the record
  fits in one piece before the ring's end; else in its queue, as today. This is a matter
  between the two, inside one call: TCP says where, TLS copies, seals and commits.
  - No user's code runs meanwhile, so nothing can be held, dropped or called in between.
  - With a queue that isn't empty, the record would overtake what is sealed already.
  - A due KeyUpdate goes first, as in `write()` today: the pieces lie elsewhere.
  - When the seal fails, TCP commits nothing, TLS wipes what it copied, and the stream is
    broken for good, as today.
  - An empty send ring begins again at its front, so small answers find room.
- **10. Our TCP takes its send ring at the first byte, and gives it back** when all is
  acknowledged, as QUIC does. A refusal moves from the SYN to the first write, which ends
  with `no_buffer_space`: a peer sees a reset. Three places take the ring's size as 0
  without one, and must take the configured size: `copies_owned` (`tcp.hpp:683`), a
  writer's `await_ready` (`stack_streams.cpp:287`: it would wait with no wake), and
  `stays()` of 0293's step 3.
- **11. Bytes that exist already keep the borrowed write,** which is awaited: under TLS as
  a piece, without TLS lent to TCP when longer than a segment. So is a long slice, by its
  `lease()`.

### Where a middle buffer is needed

Claude's reading of the sixth sentence: the caller's shape is one, and where the bytes lie
is each layer's choice. Nobody has to ask for one kind or the other.

| Case | Needed? | Whose | Lives | Costs |
|---|---|---|---|---|
| A response's rooms: each HTTP/2 stream, parts read at once, a slice held over an await | **yes**: only there does waiting harm nobody | the response's, from its pool | from the room to the end of the last write below that has a slice of it | the program's own write, and one copy into the record |
| The end of TCP's ring | yes, for that record | TLS's queue | until TCP has taken it | one copy more, for one record in 16 KiB |
| A longest record (16,406 bytes sealed) against a ring of 16 KiB | yes: it never fits | TLS's queue | the same | one copy more for big answers |
| TLS over a system's socket | yes: the kernel wants sealed bytes | TLS's queue | until the kernel has them | none: the record is made there |
| A KeyUpdate or an alert that waits | yes, with what follows it | TLS's queue | until it is empty | one copy more, rarely |
| QUIC's stream ring | yes: plain bytes are needed for a lost packet | the stream's ring | until the acknowledgment | one copy. Keeping the slices instead would save it [?] |
| Small writes with `more` on TLS | yes | TLS's plain buffer | until the record | one copy |

**No quiet connection holds one:** a buffer goes back with its last slice, and the rest
that was kept for a next small room when all is sent; TLS's queue and plain buffer come
from a warm pool while they hold something (step 2), TCP's ring too (step 1).

### Who waits

| Who | For what | Can it always come? |
|---|---|---|
| `send_room`, 16 KiB written and not sent | that some of it is sent | **yes:** all of it is written, so it needs no act of any writer, only the peer's acknowledgment or window. The time-out of a stalled response bounds that |
| The second in line | the same; each is woken in turn while less than 16 KiB wait, and takes its memory then | yes: what the first writes is on its way too |
| HTTP/2's sender, nothing written | a write | yes, or the response's end |
| `write_gather` on TLS, its queue full | the transport takes some | yes: the queue isn't empty, so a write is under way. The time-out of a write bounds it |

All of them end with the stop token, and with the connection. Nobody waits for memory.

### The layer that must keep the bytes owns them

- **12. TCP** keeps the sealed bytes in its ring, sends a lost segment again from there,
  as today, and uses the memory anew after the acknowledgment. **Nobody above owes them
  anything.** **A slow peer is back-pressure by itself:** the ring stays full, then TLS's
  queue, then the response's list, and `send_room` waits.
- **13. QUIC: the sentence holds, for other bytes.** A lost frame goes in a new packet,
  sealed anew, so what is kept is the **plain** bytes. A pass copies them into the
  datagram and seals there; that copy is no waste, for the plain bytes must survive.
- **14. A system's socket: it doesn't hold.** The kernel keeps its own copy. With
  zero-copy sending it gives ours back by a later notice, and that pays [over about 10
  KB](https://docs.kernel.org/networking/msg_zerocopy.html). Over RIO, TLS's queue would
  come from the registered pool, which saves its copy.
- **15. The last copy, ring to frame, stays.** If the card read the ring, an
  acknowledgment of the first sending could free bytes that a second still has in the
  card's queue: another record.

### Copies then

| After step | h1 TLS | h2 | h2 TLS | h3 | On Linux: h1 TLS, h2 TLS |
|---|---|---|---|---|---|
| Today | 5 | 4 | 6 | 5 | 3, 4 |
| 2: TLS takes pieces | 4 | 4 | 5 | 5 | 2, 3 |
| 3: HTTP/2 hands its bytes on as pieces | 4 | 3 | 4 | 5 | 2, 2 |
| 4: the record in TCP's ring | 3 | 3 | **3** | 5 | 2, 2 |
| 6: HTTP/3 the same; the datagram made in the frame | 3 | 3 | 3 | 3 | 2, 2 |

## Steps, and what judges them

Each is merged alone, after 0293's step 3, and measured against the one before it.

| Step | Files | Judged by |
|---|---|---|
| 0. The baseline: one answer of 200 bytes, 8 streams with small writes, and 200 KiB, through a `net::machine` | a benchmark in `libraries/net/web-server/`; `insn.py --by-function`; frames, records and segments are in `web_server_units_test` | it gives the share of copies, coroutines and timers, and how far runs differ. **Then the marks of steps 2 to 4 are set** |
| 1. TCP's send ring on demand | `tcp`, `netstack` | memory of 10,000 quiet connections; a small answer's cycles not worse; the three places and the refusal, each a test |
| 2. TLS takes pieces, seals from them into its queue, and has its buffers only while they hold something | `tls`, `tls-stream`, `web-host` | its mark, on 1, 128 and 8,192 connections, on Linux too. Its block stays 64 KiB unless the receive buffers (33,029 bytes) shrink by 261 |
| 3. HTTP/2 hands its bytes on as pieces | `http2` | its mark, for 8 streams; P50 of one connection at a low rate not worse; a stream reset during a write |
| 4. The record in TCP's ring | `tcp`, `netstack` (`tcp6_stream` too), `network` (`counted_stream` passes it on), `tls-stream` | its mark. **A `static_assert` in each composition, and a count of records made in the ring**, without which a miss means nothing. `footprint.py diff` +0 for an image without TLS |
| 5. The room and its slices. It needs none of the others | `buffer`, `http`, `http2`, `http3` | users in the tree: JSON rows as a stream, and a file whose parts are read at once; a small answer's cycles not worse; HTTP/1.1's send pass counted, in cycles and bytes |
| 6. HTTP/3 and the UDP frame | `http3`, `quic`, `netstack`'s UDP | datagrams the same, cycles fewer |

**The mark** is written into this record after step 0 and before the step's code: the
smallest saving in cycles of a whole answer that is worth the change, with the number of
pairs, old and new by turns, that shows it at 95 % confidence. The interval's lower end
has to reach it. **A miss refuses that step alone:** 3 and 4 each stand without the other,
and 5 without both.

Tests: a record at every offset of the ring; a KeyUpdate due at a record, and one answered
before it; a failed seal; each row of item 5's table; a client that leaves with a read, a
write and a waiter under way; several waiters; refused memory at each place; item 6's
numbers for each length of what is held; a quiet connection that holds nothing.

## What is not known

| Question | Measurement |
|---|---|
| What share of a whole small answer are the copies, coroutines and timers? | step 0 |
| How much of the gain do warm buffers bring alone? | steps 1 and 2 |
| How much of a response may be on its way? 16 KiB is a guess | step 5, a file: 8, 16 and 64 KiB |
| Where the list lies, and what it takes for many small slices | step 5; the model's grows without a bound, up to refused memory |
| Would big answers do better in a ring of 32 KiB, or in shorter records? | step 4: 200 KiB, with a delay to the peer |
| Can QUIC keep the slices until the acknowledgment, in place of its ring? | step 6 |
| When does Windows give back what RIO sent? | a send to a peer that acknowledges late |

## Evidence

The programs of 2026-12-31 aren't kept in the tree. The cycles were taken at a load
average of 4 to 16, so small differences mean nothing. The shape of items 1 to 9 was
compiled and run with GCC 14 and Clang 20, also under the address sanitizer, with
stand-ins for TCP, TLS, HTTP/2's core and the disk, and the tree's own `share()`, slices,
leases, tasks and JSON writer: 120 rounds of 10 streams over one connection (the owner's
sketch, a line, JSON, lengths made after their texts, and six files whose parts arrive in
random order), with slow peers, KeyUpdates and resets. `send_room` waited 1,571 times.
Each body arrived whole, or cut where it was reset, and at the end no buffer was held.
Item 5's table ran too, and a reset with a read, a write and a waiter under way. **Not
modelled:** HTTP/1.1's send pass, the debug sum, the count at the response's end.

100 bytes through room, frame and record into TCP's ring, without a cipher, took at best
102 cycles by a plain function, a callback and an awaited room alike, in the first shape.
Written as 1, 2, 4 and 10 slices that don't touch: 136, 170, 238 and 510 (Clang 102, 136,
238, 476), so about 40 for each slice. The other projects were read at the links above.
