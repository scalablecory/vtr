# 0294: A stream lends its room, for the length of a call

- Status: proposed
- Date: 2026-12-31
- Phase: 16
- Governs: `libraries/io/async-io/`, `libraries/io/simulation/`,
  `libraries/security/tls-stream/`, `libraries/net/tcp/`, `libraries/net/netstack/`,
  `libraries/net/http/`, `libraries/net/http2/`, `libraries/net/http3/`,
  `libraries/net/quic/`, `libraries/net/web-server/`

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
  lent to TCP until it is acknowledged, at most 8 at a time (`send_buffer.hpp:55`), so it
  has 2 copies. A shorter one is copied, to have its buffer back (`tcp.hpp:683`).
- virtio and NetVSC send from the frame's memory (`net_impl.hpp:230`,
  `netvsc_lane_impl.hpp:102`): no copy of ours.
- io_uring hands the kernel an address; nothing of ours is registered for sending. Its
  zero-copy send exists for owned writes and is off (`ring.cpp:556`). IOCP: one `WSASend`.
- RIO copies what doesn't lie in its registered pool (`stream.cpp:273`); a stream waits in
  a registered slot of 1 KiB. No web server of ours runs over it yet.
- Bytes that exist already and are forwarded (a cached file) leave out the first row.

### What a quiet connection holds [R]

| | Held while it waits |
|---|---|
| Native TCP | 16 KiB to receive and **16 KiB to send**, from its first moment to its last (`stack_tcp.cpp:56`): with 10,000 connections 156 MiB for sending alone |
| TLS | a block of 64 KiB; for sending 4,096 plain and 16,645 sealed (`https.hpp:211`). Only touched pages count on Linux |
| HTTP/1.1, HTTP/2 | the receive buffer. HTTP/2 gives its output back while it reads (`server_impl.hpp:261`); a response buffer lives as long as its request |
| QUIC | no ring once all is acknowledged (`on_demand.cpp:123`) |

### What the copies cost [M]

Copies and AES-128-GCM alone, no TCP and no coroutine: Ryzen 9 5950X, GCC 14, cycles of
the time-stamp counter, on a busy computer, two runs that agree within 11 %. "Today" is
the last four rows of HTTP/2 over TLS above; "lent" writes from the response buffer into
TCP's ring, seals there, and copies into the frame.

| | Today | Lent |
|---|---|---|
| 200 bytes, one connection | 1,122 | 1,020 |
| 4 KiB, one connection | 10,574 to 10,676 | 10,132 |
| 200 KiB, one connection | about 529,000 | 495,000 to 497,000 |
| 200 bytes, 8,192 connections by turns | 1,936 to 1,981 | 1,488 to 1,652 |
| 1,400 bytes, 8,192 connections by turns | 6,078 to 6,280 | 4,713 to 4,764 |

The 200 KiB were lent from a ring that holds a whole record; ours doesn't (item 11).

**So the copies are not the reason by themselves.** Where all is in the cache, lending
saves 4 to 9 % of this work. It counts where each connection's own buffers have left the
cache: 300 to 500 cycles for a small answer, some 1,400 for a full packet. What share of a
whole answer that is, is not known [?]. Lending has more for it: one owner of the bytes,
no coroutine and no timer where there is room, and two buffers fewer that are touched.

### What others do

| | What decides something here |
|---|---|
| [System.IO.Pipelines](https://learn.microsoft.com/en-us/dotnet/standard/io/pipelines) | `GetMemory(least)`, `Advance(n)`, `FlushAsync`. The memory may be held over an `await`, and the page has a list of ways to go wrong: writing into it after `Advance`, asking for it during a flush, completing with bytes left. The size is a wish for a least; nothing says what fills a packet |
| [Kestrel's HTTP/2](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http2/Http2OutputProducer.cs) | a pipe **for each stream**. One reader takes the ready streams from a channel and [copies](https://github.com/dotnet/aspnetcore/blob/main/src/Servers/Kestrel/Core/src/Internal/Http2/Http2FrameWriter.cs) their bytes behind a frame header into the connection's pipe. A handler never gets the connection's memory. After the end it gets "fake memory", which is thrown away |
| [nghttp2](https://nghttp2.org/documentation/types.html) | the library calls the program with a buffer and a length: a loan for the length of a call. For bytes that exist already there is a second way (`NO_COPY`) |
| [MsQuic](https://github.com/microsoft/msquic/blob/main/docs/Streams.md) | copies by default; without that it keeps the program's buffers until the acknowledgment, and tells how much to keep under way |

Not checked: hyper's and Netty's HTTP/2 output, and when Windows gives a sent buffer back.

## Alternatives

| | A. The stream only says what fills a packet | B. A loan that its holder keeps, over an await too (Pipelines) | C. A loan for the length of a call |
|---|---|---|---|
| Copies, HTTP/2 over TLS, native | 6 | 2 or 3 | 3 |
| Who can hold up a connection | nobody | a handler that awaits with a loan: all behind it in the order wait | nobody: nothing else runs meanwhile |
| Never given back, stream closed, moved or canceled under it | can't be | each needs a rule and a check | can't be |
| Cost where unused | nothing | a state in each stream | nothing |
| Packets | right | right | right, the same numbers |

A alone was taken seriously: it is the owner's first two sentences, and with 0293's levels
TCP fills its packets already. In our stack the numbers save no segment beyond 0293's
goals. They serve who must decide **how much to gather**, and a socket that can't hold. So
A is a part of C (item 3). B is what System.IO.Pipelines does; its list of mistakes is the
reason against it, and Kestrel itself doesn't give a handler the connection's memory.

**Room for each HTTP/2 stream:** who has it?

| | Copies less | Memory of a quiet connection | A slow handler | Order and windows |
|---|---|---|---|---|
| The connection's room, until the handler suspends | 1 more | none | harms nobody | whoever writes first goes first, not RFC 9218's priority; a second sender in the connection |
| A place reserved in the connection's room | 1 more | the room, held | **stops every stream behind it**: neither the record nor TCP can go past the gap | the window is taken before the bytes exist |
| **The stream's own buffer from the pool, as today** | 0 | none | harms nobody | decided when the frame is made |

The last is taken. The copy that remains is also the one that puts streams into one
packet.

## Decision

- **1. An optional part of a stream, `io::lends`:** two calls and a question, beside
  `owned_write_stream` and `gather_write_stream`. A stream without it is as good a stream;
  one that has it and isn't asked pays nothing.

```cpp
struct packets { std::size_t first, each; };       // 0: not known
struct room { std::span<std::byte> bytes; packets fill; };
struct filled { std::size_t bytes = 0; write_mode mode = io::write; };

bool s.fill(std::size_t least, F give);            // F: filled(room). false: no room now
co_await s.room_for(least, stop);                  // until `fill(least, ...)` has some
packets s.next_packets() const noexcept;
```

- **2. `fill` calls `give` once, before it returns, with room for `least` bytes or more.**
  It writes from the front, and what it says it wrote is written to the stream with that
  level, as by `write`. A promise (`more`) and an `end` mean what 0293 says. Zero bytes
  are an empty write.
- **3. The packets are a hint.** `first` bytes fill the packet that is begun, `each` more
  fill one further. `first` is the least that is worth giving back unless it is urgent.
  Each layer takes off its own: TLS 22 for the record (5 in front, 17 behind), HTTP/2 9
  for a frame. Nobody's correctness rests on them: the segment size falls, others fill the
  packet, a window closes. Systems' sockets say 0 until somebody needs more.
- **4. A loan can't outlive the call, so most of its hazards don't exist.** `give` is a
  plain function; a coroutine returns a task and doesn't compile there. While it runs
  nothing else does.

| | What happens |
|---|---|
| Given back in part, or not at all | the rest was never the stream's; nothing is sent |
| `give` throws | nothing is taken, the stream is as before, the exception goes on |
| More bytes than the room | panics |
| `give` writes, closes, moves or destroys the stream, or asks it for room | panics: one bit, tested in each stream's contract suite |
| `give` keeps the span | the one hole, as with every span. The simulated stream lends memory of its own that it overwrites after the call, so a test sees it |
| The connection ended, or was shut down | `fill` throws as `write` does; `give` isn't called |
| No memory, or a slow peer holds it all | `false`; `room_for` waits, with the caller's time-out as for a write. Its ends are those of a write |

- **5. A loan is a call; what must live over an await is a lease.** To read a file
  straight into an answer, the response stream gives a buffer of its own pool, with the
  room for framing around it: `out.buffer()`, then `out.write(std::move(piece))`. That is
  0053's source of buffers, as `io::stream` has it in `buffers()`.
- **6. How it fits the one I/O concept (`INTENT.md`).** All platforms have memory that
  they send best: TCP's ring, a registered region, or none. `buffers()` names it for bytes
  that are held; `fill` lends it for bytes that are made now. A platform that has none
  lends TLS's queue, or nothing. So what is above is written once.

### The layer that must keep the bytes owns them

- **7. TCP** keeps the sealed bytes in its ring where they were made, sends a lost segment
  again from there, and lends the memory anew after the acknowledgment. That a lost packet
  finds its bytes in the ring is so today; new is that they get there without a detour,
  and that nobody above owes them anything. Compare:

| | Who keeps the bytes until the acknowledgment | What the caller must know |
|---|---|---|
| `write(lease)` | TCP, a copy | the lease is back when the write ends |
| `write_owned`, `io::stream`'s borrowed write (0119) | the caller's memory, in TCP's queue | don't touch it until then; 8 at a time |
| `fill` | TCP, the only one there is | nothing |

  **A slow peer is back-pressure by itself:** what it hasn't acknowledged isn't free, so there
  is no room to lend, and the layer above stops making bytes. It needs no limit of its own.
- **8. The last copy, ring to frame, stays.** A card reads the memory after `try_transmit`
  returned. If it read the ring, an acknowledgment of the first sending could free bytes
  that a second sending still has in the card's queue, and other bytes would leave under
  the old header. That needs a count for each range and scattered sending in three
  drivers: another record, if [M] ever asks for it.
- **9. QUIC: the sentence holds, for other bytes.** A lost frame goes in a new packet with
  a new number, sealed anew, so what is kept is the **plain** bytes, in the stream's ring,
  and the sealed ones are never needed again. That is so already: a pass copies the ring
  into the datagram and seals there. That one copy is no waste, for the plain bytes must
  survive the sealing. So the ring is what QUIC can lend, **to each stream its own**,
  without the question of who goes first. And a datagram's memory is what a UDP socket can
  lend to QUIC.
- **10. A system's socket: it doesn't hold.** The kernel keeps its own copy and sends
  again from that. TLS lends its queue, free again when the kernel has taken the bytes.
  With zero-copy sending the kernel gives the memory back only by a later notice, and it
  pays [over about 10 KB](https://docs.kernel.org/networking/msg_zerocopy.html). Over RIO,
  TLS's queue would come from the registered pool, which saves its copy; when Windows
  gives it back is to be measured.

### Each layer

- **11. TLS lends the inside of a record** and seals it in place, in the room of the
  stream below or in its own queue. One loan is one record. A record may end anywhere in a
  packet, for the segments are full either way; one that ends where a packet ends only
  helps a receiver, who can open it one packet sooner. What `more` gathers from small
  writes stays in the plain buffer, as 0293 says, and comes first in the next record.
  TLS's queue remains for the handshake, alerts and where the ring has too little room.
  When `give` throws, TLS wipes the room: plain text mustn't stay in TCP's pool.

  **A big answer is the weak place.** A longest record is 16,406 bytes sealed, and our
  ring has 16,384, partly unacknowledged. So a big answer either goes through the queue as
  today and gains nothing, or in shorter records, 22 bytes and one more sealing each, or
  needs a ring of 32 KiB. Step 1 takes the queue whenever the room is under a record that
  is waiting whole; the ring's size is then measured by itself.
- **12. HTTP/2 fills once a turn,** when it knows who is ready: the heads that it has,
  then DATA of the most urgent streams, straight from their buffers. A frame's length, the
  windows and the priority are known then, so nothing is written afterwards. Full: `more`,
  and again. Dry: `write`. A flush of 0293's step 7 is the same with `flush`. We send no
  padding.
- **13. HTTP/1.1 changes nothing:** a chunk's size already goes into the room in front of
  the buffer (`frame_chunk`), and `write` of TLS uses the loan itself.
- **14. Bytes that exist already keep the borrowed write.** Under TLS a loan costs them no
  copy more, since they have to be moved to be sealed. Without TLS, `write_owned` or a
  borrowed write is right for what is longer than a segment; below that copying is.
- **15. Our TCP takes its send ring when there are bytes, and gives it back** when all are
  acknowledged, as QUIC does. A quiet connection then holds none, small answers find a
  ring that is warm and begins at its front, and a dry pool is "no room". It stands alone,
  without lending, and may be worth more.

```cpp
// A handler: thinks of no packets, and may ask.
void operator()(const http::request&, http::response& to) { to.write("hello"); }
while (auto row = co_await rows.next())
  co_await out.write(row->text);                     // full units go as they fill
if (gathered >= out.next_packets().first) ...        // who gathers itself

// Who writes JSON, a template, a picture: into the response's own buffer. Then a file.
co_await out.fill(64, [&](io::room to) -> io::filled { return {format(row, to.bytes)}; });
auto piece = co_await out.buffer();
co_await file.read(piece);
co_await out.write(std::move(piece));

// A protocol over a stream: HTTP/2 over TLS or TCP, whichever it is.
if (!below.fill(least, [&](io::room to) -> io::filled {
      const std::size_t n = frames_into(to.bytes);
      return {n, next_stream() != 0 ? io::more : io::write};
    }))
  co_await below.room_for(least, stop);

// TLS, for whoever is above.
return below.fill(least + 22, [&](io::room to) -> io::filled {
  const io::filled got = give(to.within(5, 17));
  return {seal_in_place(to.bytes, got.bytes), got.mode};
});
```

- **16. A handler's `fill` is awaited,** since a full buffer has to go first. Its room is
  the response's, never the connection's.
- **17. Type-erased:** the tree has no such stream (`io::stream` is a concept). One would
  take `give` as two pointers, and say `false` for a stream that doesn't lend.
- **18. Reading** has the thought already, and further than Pipelines: `io::stream`'s
  `read` gives the buffer that the bytes arrived in, as a lease that may be kept, where
  `PipeReader` takes its memory back at `AdvanceTo`. TLS opens a record in place and then
  copies it out (`stream_state.hpp:102`); a loan for a call would save that copy. Not part
  of this.

### Copies then, on the native stack

| | h1 TLS | h2 | h2 TLS | h3 |
|---|---|---|---|---|
| Today | 5 | 4 | 6 | 5 |
| Step 1: TLS's `write` seals in TCP's ring | 3 | 4 | 4 | 5 |
| Step 3: HTTP/2 fills | 3 | 3 | **3** | 5 |
| Step 5: HTTP/3 writes to the ring, QUIC into the frame | 3 | 3 | 3 | 3 |

With TLS over TCP this is for what finds room in the ring; a big answer keeps today's two
copies more until item 11's question is answered. On Linux and Windows HTTP/2 over TLS
goes from 4 to 2, and the kernel's copy stays.

## Steps, and what judges them

Each is merged alone, after 0293's step 3. A step that fails its judge is taken out again.

| Step | Files | Judged by |
|---|---|---|
| 0. The baseline: instructions for one answer of 200 bytes, 8 streams with small writes, and 200 KiB, through a `net::machine`, function by function | a benchmark in `libraries/net/web-server/`, `insn.py --by-function`; the counts of frames, records and segments are in `web_server_units_test` | it says what share the copies, coroutines and timers have |
| **1. The smallest that proves or refutes it:** our TCP lends, and TLS's `write` seals there. Nobody above changes | `concepts.hpp` and a header for `room` in `libraries/io/async-io/`; the simulated stream; `tcp`, `netstack`, `tls-stream` | records and segments the same; fewer instructions for the small answer, and **3 % fewer cycles for it on 8,192 connections**, by turns with the old code. `footprint.py diff`: +0 for an image without TLS |
| 2. TCP's send ring on demand (item 15) | `tcp`, `netstack` | memory of 10,000 quiet connections; a small answer's cycles not worse |
| 3. TLS and HTTP/2 `fill` | `tls-stream`, `http2`; a handler's `next_packets` | step 0's three programs; P50 of one connection at a low rate not worse; the twins with small windows and lost frames |
| 4. The response's `fill` and `buffer()` | `http`, `http2`, `http3`: one shape in all three | a user in the tree: JSON rows as a stream, a file |
| 5. HTTP/3 and the UDP frame | `http3`, `quic`, `netstack`'s UDP | datagrams the same, instructions fewer |

If step 1 misses its mark, items 3 and 15 are kept and the rest is refused: this record
then says so. The 3 % is Claude's choice: less is not worth a further part of a public
concept.

Tests, beside the contract suite's rows for item 4: a segment is lost after its room was
lent again as far as it was free, and the peer reads the right bytes; a peer that
acknowledges nothing makes `fill` say `false` and nothing grows; the numbers of item 3
give no short segment, for each length of what is held.

## Consequences

- HTTP/2's output buffer stays, for heads and control frames, which are made while a
  request is read.
- TLS's sender coroutine doesn't start for a write that finds room. On a system's socket
  it stays.
- The block of 64 KiB for a secure connection doesn't shrink by this: the two receive
  buffers alone (16,645 and 16,384) are over 32 KiB, and pages come in powers of two.

## What is not known

| Question | Measurement |
|---|---|
| What share of a whole small answer are the copies, coroutines and timers? | step 0 |
| Do cold buffers cost in a whole server what they cost in the small program? | step 1, on 1, 128 and 8,192 connections |
| Is lending still faster than a ring on demand alone, which makes the ring warm? | steps 1 and 2, each without the other |
| What is best for a big answer: the queue, shorter records, or a larger ring? | step 1: 200 KiB with rings of 16 and 32 KiB |
| When does Windows give back what RIO sent: when taken, or acknowledged? | a send to a peer that acknowledges late |

## Evidence

Two programs of 2026-12-31 (not kept in the tree) gave the table of cycles; the load
average was 10 to 14, and in the first run of the second program some rows that aren't
quoted here were up to ten times too high, so small differences mean nothing. A third
compiled the shape of items 1 to 4 with GCC 14 and Clang 20: a loan through TLS over a TCP
that holds 0, 100, 1,430 or 1,447 bytes ends with a full segment each time, a throwing
`give` leaves the stream as it was, and a coroutine isn't accepted. The other projects
were read that day at the links above.
