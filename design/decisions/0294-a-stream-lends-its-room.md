# 0294: Who writes gets a room to fill, and each layer below takes the pieces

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
5. "I wonder if there is an awaitable get-send-buffer operation. Once the caller has the
   buffer it can fill and commit it synchronously."
6. "A middle buffer may be needed"
7. "The lower layer could lend a buffer and let the caller write chunks of it out of
   order. That enables concurrent buffer filling."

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
| ChaCha20-Poly1305, 16,383 bytes | 126,582 | 125,392 | 125,970 |
| ChaCha20-Poly1305, 8 pieces of 209 | 13,838 | 14,654 | 13,736 |

**A copy straight into the record's place costs up to 4 %, and sealing apart gives back 1
% at best.** With small pieces it costs a third more, as each seam breaks the wide loop.
So the pass that would need no copy is possible, and not worth a change of `crypto`.

### What others do

| | What decides something here |
|---|---|
| [System.IO.Pipelines](https://learn.microsoft.com/en-us/dotnet/standard/io/pipelines) | `GetMemory(least)`, `Advance(n)`, any number of times, then `FlushAsync`. The memory may be held over an `await`, and the page lists ways to go wrong: writing after `Advance`, asking during a flush, completing with bytes left. One place at a time, and nothing says what fills a packet |
| [Kestrel's HTTP/2](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http2/Http2OutputProducer.cs) | a pipe **for each stream**: a middle buffer. One reader [copies](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http2/Http2FrameWriter.cs) the ready streams' bytes behind a frame header into the connection's pipe |
| [Kestrel's HTTP/1.1](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http/Http1OutputProducer.cs) | one answer at a time, so once it has begun a handler does get the connection's own memory |
| [nghttp2](https://nghttp2.org/documentation/types.html) | the library calls the program with a buffer and a length. For bytes that exist already there is a second way (`NO_COPY`) |
| [MsQuic](https://github.com/microsoft/msquic/blob/main/docs/Streams.md) | copies by default; without that it keeps the program's buffers until the acknowledgment |

Not checked: hyper's and Netty's HTTP/2 output, and when Windows gives a sent buffer back.

## Alternatives

| | A. Only say what fills a packet | B. A room in TCP's ring or a record, by a callback | C. The same room, awaited, then filled and committed | **D. A room in a middle buffer; the layers below take pieces** |
|---|---|---|---|---|
| Copies, HTTP/2 over TLS: native, on Linux | 6, 4 | 3, 2 | 3, 2 | **3, 2** (sealed apart 2, 1: not worth it, above) |
| Held over an await | | doesn't compile | breaks: the reading side's KeyUpdate would be sealed over it, TLS's queue moves, the ring goes to another connection | **harmless** |
| What finds that | | the compiler | one comparison for each `poll()` of our stack, in release; over a system's socket only a collision. clang-tidy's `misc-coroutine-hostile-raii` too | nothing has to |
| Several at once, in any order | | no | no: a gap in the ring or in a record stops all | **yes** |
| Plain bytes in TCP's memory while user code runs, the ring's end, a wait for room there | | a rule for each | the same, and a room that may be gone between wake-up and resumption | don't arise |

- **A** is the owner's first two sentences, and a part of D (item 6).
- **B** was this record's first choice. Its form made most mistakes impossible, but it
  reads badly. **C** is the fifth sentence taken at the connection. It reads as it should,
  and buys that with checks at run time.
- **D is C's shape at the place where the sixth and seventh sentences put it.** It has as
  many copies as B and C: who fills a room in the ring copies into it from the response's
  buffer, and in D the layer below makes that copy, by itself, inside one call. The caller
  needs no rule for it.

**A place reserved in one buffer, weighed again** (Claude's reading of the seventh):

| | One buffer for the whole connection | **A buffer for each place, the response's own** |
|---|---|---|
| Several HTTP/2 streams | works, if chunks are taken as they are committed; but the slowest holds the memory of all, and a chunk given back in part leaves a hole | the same order, and a stream holds only its own |
| One body, its parts read at once | works | works. This case gains most: today its parts are read one after the other |
| Many small places | less memory | those that follow each other share a buffer (item 2) |

## Decision

- **1. Who writes gets a room.** `co_await out.send_room(least)` gives a place in the
  response, in a buffer of its own; it is filled, and committed without an await. It is
  the same in HTTP/1.1, HTTP/2 and HTTP/3.

```cpp
// A line whose longest size is known.
auto room = co_await out.send_room(32);
if (!room)
  co_return;                                       // no memory
const int n = std::snprintf(reinterpret_cast<char*>(room.bytes().data()), 32, "tick %d\n", 7);
room.commit(static_cast<std::size_t>(n), io::flush);

// JSON, a template: text of any length, over as many buffers as it takes.
json::basic_writer<response::sink> w(out.text());

// A file, whose parts are read at once and arrive in any order.
vtr::task<void> part(response::room room, disk& from, std::size_t at) {
  auto got = co_await from.read(at, room.lease()); // the read owns the buffer meanwhile
  room.commit(std::move(got.buffer));
}
```

- **2. Places.** A room for at least `least` bytes goes on behind what the last buffer
  holds, when that is committed and has room; else it is a new buffer. Without a number it
  is a whole buffer, and only such a room can be given to a read (`lease()`). A buffer
  keeps free in front what a frame needs (9 bytes for HTTP/2, 18 for a chunk's size in
  HTTP/1.1).
- **3. Order.** Within a response the bytes go **in the order in which the rooms were
  taken**, whatever the order of the commits: a body has an order. What is behind a room
  that isn't committed waits, in that response alone. Between streams, chunks go as they
  are committed, by RFC 9218's priority: frames of different streams have no order.
- **4. `commit(n, mode)`** never waits. `more` is the default, as for a response's
  `write`. `write` and `flush` count once all in front is committed too. HTTP/2 debits its
  windows when it makes the frame, not at the commit.
- **5. What can go wrong with a room:**

| | What happens |
|---|---|
| Held over an await | nothing: the memory is the response's own, and an operation that writes into it owns it (`lease()`), also when the stream ends meanwhile |
| Given back in part, or `commit(0)` | the rest isn't sent, and leaves no hole |
| Dropped without a commit, by an exception too | a hole in the body, so **that response fails**, as `abort()` does: the peer never takes a cut body for a whole one. Other streams go on |
| Committed twice, or more than the room | panics, in release too |
| `finish()` with a room still out | the response fails, as when it is dropped |
| The stream was reset, or the client left | the commit does nothing, and the buffer goes back. Who waits for a room is woken, and told that the response has ended |
| Memory is refused | the room is empty and says `no_buffer_space`, at once (0124) |
| It would outlive the response | as with `out` itself: a room is kept no longer. A count, asserted when the response ends |

- **6. The packets' numbers.** Each stream answers `next_packets()`: `first` bytes fill
  the packet that is begun, `each` more fill one further. TLS takes off 22 for its record,
  HTTP/2 9 for a frame; where no more than that is left, `first` is counted to the end of
  the next packet. `room.fill()` gives them to the writer. They are a hint: the segment
  size falls, others fill the packet. 0, 0 is "not known", as over a system's socket.
- **7. Each layer below takes pieces,** by `write_gather`, which our TCP, io_uring, IOCP
  and the simulated stream have already. TLS gets it: it takes the pieces' bytes into one
  record and is done with them, so it needs no coroutine and no time-out unless its queue
  is full.
- **8. HTTP/2 hands on the committed chunks themselves,** each with its frame's header
  written into the room in front of it (for a chunk that was sent in part, over bytes that
  have gone). Its own output buffer then has heads and control frames only. **It holds the
  chunks' buffers until the write is complete,** also when the stream is reset meanwhile.
  A header block that was cut is finished before any DATA. A write has 8 pieces at most;
  when there are more, `more`.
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
- **11. Bytes that exist already keep the borrowed write:** under TLS as a piece, without
  TLS lent to TCP when longer than a segment.

### Where a middle buffer is needed

Claude's reading of the sixth sentence: the caller's shape is one, and where the bytes lie
is each layer's choice. Nobody has to ask for one kind or the other.

| Case | Needed? | Whose | Lives | Costs |
|---|---|---|---|---|
| A response's places: each HTTP/2 stream, parts read at once, a room held over an await | **yes**: only there does waiting harm nobody | the response's, from its pool | from the room to the end of the write that sent it | the program's own write, and one copy into the record |
| The end of TCP's ring | yes, for that record | TLS's queue | until TCP has taken it | one copy more, for one record in 16 KiB |
| A longest record (16,406 bytes sealed) against a ring of 16 KiB | yes: it never fits | TLS's queue | the same | one copy more for big answers |
| TLS over a system's socket | yes: the kernel wants sealed bytes | TLS's queue | until the kernel has them | none: the record is made there |
| A KeyUpdate or an alert that waits | yes, with what follows it | TLS's queue | until it is empty | one copy more, rarely |
| QUIC's stream ring | yes: plain bytes are needed for a lost packet | the stream's ring | until the acknowledgment | one copy. Keeping the chunks' buffers instead would save it [?] |
| Small writes with `more` on TLS | yes | TLS's plain buffer | until the record | one copy |

**No quiet connection holds one:** places go back with their last byte, TLS's queue and
plain buffer come from a warm pool while they hold something (step 2), TCP's ring too
(step 1).

### Who waits

| Who | For what | Can it always come? |
|---|---|---|
| `send_room`, all places taken | that the first is sent: after its commit, by the peer's acknowledgment or window | not when who waits holds the first itself: it took more rooms than there are places, and filled none. Only the time-out of a stalled response ends that, so the guide says "fill before you take more" |
| The second in line | its turn. **The place is given at the wake-up, and the memory taken then,** so nothing can be gone when it resumes; a refusal is its answer | as above |
| HTTP/2's sender, nothing committed | a commit | yes, or the response's end |
| `write_gather` on TLS, its queue full | the transport takes some | yes: the queue isn't empty, so a write is under way. The time-out of a write bounds it |
| Who asks for memory | nothing: refused at once | |

All of them end with the stop token, and with the connection.

### The layer that must keep the bytes owns them

- **12. TCP** keeps the sealed bytes in its ring, sends a lost segment again from there,
  and uses the memory anew after the acknowledgment. That is so today; new is that the
  bytes get there without a detour. **Nobody above owes them anything**, where 0119's
  borrowed write asks that they stay until then. **A slow peer is back-pressure by
  itself:** the ring stays full, then TLS's queue, then the response's places, and
  `send_room` waits.
- **13. QUIC: the sentence holds, for other bytes.** A lost frame goes in a new packet
  with a new number, sealed anew, so what is kept is the **plain** bytes. A pass copies
  them into the datagram and seals there; that copy is no waste, for the plain bytes must
  survive.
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
| 3: HTTP/2 hands its chunks on | 4 | 3 | 4 | 5 | 2, 2 |
| 4: the record in TCP's ring | 3 | 3 | **3** | 5 | 2, 2 |
| 6: HTTP/3 the same; the datagram made in the frame | 3 | 3 | 3 | 3 | 2, 2 |

## Steps, and what judges them

Each is merged alone, after 0293's step 3, and measured against the one before it.

| Step | Files | Judged by |
|---|---|---|
| 0. The baseline: one answer of 200 bytes, 8 streams with small writes, and 200 KiB, through a `net::machine` | a benchmark in `libraries/net/web-server/`; `insn.py --by-function`; frames, records and segments are in `web_server_units_test` | it gives the share of copies, coroutines and timers, and how far runs differ. **Then the marks of steps 2 to 4 are set** |
| 1. TCP's send ring on demand | `tcp`, `netstack` | memory of 10,000 quiet connections; a small answer's cycles not worse; the three places and the refusal, each a test |
| 2. TLS takes pieces, seals from them into its queue, and has its buffers only while they hold something | `tls`, `tls-stream`, `web-host` | its mark, on 1, 128 and 8,192 connections, on Linux too. Its block stays 64 KiB unless the receive buffers (33,029 bytes) shrink by 261 |
| 3. HTTP/2 hands its chunks on | `http2` | its mark, for 8 streams; P50 of one connection at a low rate not worse; a stream reset during a write |
| 4. The record in TCP's ring | `tcp`, `netstack` (`tcp6_stream` too), `network` (`counted_stream` passes it on), `tls-stream` | its mark. **A `static_assert` in each composition, and a count of records made in the ring**, without which a miss means nothing. `footprint.py diff` +0 for an image without TLS |
| 5. The room, for whoever writes a response. It needs none of the others | `http`, `http2`, `http3` | users in the tree: JSON rows as a stream, and a file whose parts are read at once; a small answer's cycles not worse |
| 6. HTTP/3 and the UDP frame | `http3`, `quic`, `netstack`'s UDP | datagrams the same, cycles fewer |

**The mark** is written into this record after step 0 and before the step's code: the
smallest saving in cycles of a whole answer that is worth the change, with the number of
pairs, old and new by turns, that shows it at 95 % confidence. The interval's lower end
has to reach it. **A miss refuses that step alone:** 3 and 4 each stand without the other,
and 5 without both.

Tests: a record at every offset of the ring; a KeyUpdate due at a record, and one answered
before it; a failed seal; commits in every order of four rooms; a room dropped, and one
thrown past; a client that leaves with rooms out and a read under way; more waiters than
places; refused memory at each place; item 6's numbers for each length of what is held;
and that a quiet connection holds nothing.

## What is not known

| Question | Measurement |
|---|---|
| What share of a whole small answer are the copies, coroutines and timers? | step 0 |
| How much of the gain do warm buffers bring alone? | steps 1 and 2 |
| How many places may a response have? Each is 4 KiB while it is out | step 5, a file: 1, 4 and 8 |
| A part of unknown size that is longer than its room, with rooms behind it | a user who needs it; until then such text goes in order, by the sink |
| Would big answers do better in a ring of 32 KiB, or in shorter records? | step 4: 200 KiB, with a delay to the peer |
| Can QUIC keep the chunks' buffers until the acknowledgment, in place of its ring? | step 6 |
| When does Windows give back what RIO sent: when taken, or acknowledged? | a send to a peer that acknowledges late |

## Evidence

The programs of 2026-12-31 aren't kept in the tree. The cycles were taken at a load
average of 7 to 14, so small differences mean nothing. The shape of items 1 to 9 was
compiled and run with GCC 14 and Clang 20, also under the address sanitizer, with
stand-ins for TCP, TLS, HTTP/2's core and the disk, and the tree's own leases, tasks and
JSON writer: 300 rounds of 8 streams over one connection, six of them files whose parts
arrive in random order, with KeyUpdate answers in between. Each body arrived whole, each
record in its order, and at the end no buffer was held. **Not run yet:** a stream that is
reset with rooms out, a read under way and somebody waiting (item 5), and the machine code
of an awaited room against a callback. The awaiter isn't a coroutine, so it makes no frame
of its own; what it costs isn't known. The other projects were read that day at the links
above.
