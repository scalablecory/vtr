# The copies between a response and the card

A design note of phase 16, item "Fewer copies below a response" in
[phase-16-details.md](phase-16-details.md). It was a part of decision 0294 until that
record's second reader found that the shape for who writes doesn't need it, nor it the
shape. Nothing of it is built. **[R]**: read in the code at 5db85bdaa. **[M]**: measured
by small programs on 2026-12-31. **[?]**: to be counted.

## Where the bytes of a body are copied today [R]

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

## What a quiet connection holds [R]

| | Held while it waits |
|---|---|
| Native TCP | 16 KiB to receive (the UEFI host 128) and **16 KiB to send**, from its first moment to its last (`stack_tcp.cpp:56`): with 10,000 connections 156 MiB for sending alone |
| TLS | a block of 64 KiB; for sending 4,096 plain and 16,645 sealed (`https.hpp:211`). Only touched pages count on Linux |
| HTTP/1.1, HTTP/2 | the receive buffer. HTTP/2 gives its output back while it reads (`server_impl.hpp:261`); a response buffer lives as long as its request |
| QUIC | no ring once all is acknowledged (`on_demand.cpp:123`) |

## What the copies cost [M]

Copies and AES-128-GCM alone, no TCP and no coroutine: Ryzen 9 5950X, GCC 14, cycles of
the time-stamp counter, which moves in steps of 34. The computer was busy (load 7 to 14),
and two runs agree within 11 %. "Today" is the last four rows of HTTP/2 over TLS above;
"three fewer" copies from the response buffer into TCP's ring, seals there, and copies
into the frame, as after step D.

| | Today | Three fewer |
|---|---|---|
| 200 bytes, one connection | 1,122 | 1,020 |
| 4 KiB, one connection | 10,574 to 10,676 | 10,132 |
| 200 KiB, one connection, in a ring that holds a whole record (ours doesn't) | about 529,000 | 495,000 to 497,000 |
| 200 bytes, 8,192 connections by turns | 1,936 to 1,981 | 1,488 to 1,652 |
| 1,400 bytes, 8,192 connections by turns | 6,078 to 6,280 | 4,713 to 4,764 |

**So the copies are not a reason by themselves.** Where all is in the cache they are 4 to
9 % of this work. They count where each connection's own buffers have left the cache: 300
to 500 cycles for a small answer, some 1,400 for a full packet. What share of a whole
answer that is, isn't known [?]. Warm buffers may win much of it (steps A and B).

**Sealing from one memory into another [M].** Both our ciphers can (`concepts.hpp:32`),
and write the tag in a second pass. TLS's `seal` moves the bytes first, since the record's
type stands behind them in one piece (`record.hpp:177`). A small program sealed from
pieces into another memory. The least of 4,000 runs; shorter records differed by less than
two steps of the counter, which says nothing, and aren't in the table.

| | Copied to the record, sealed there | Sealed apart | Already there |
|---|---|---|---|
| GCM, 16,383 bytes | 37,570 | 37,196 | 37,026 |
| GCM, 8 pieces of 209 | **4,386** | **5,814** | 4,250 |
| ChaCha20-Poly1305, 8 pieces of 209 | 13,838 | 14,654 | 13,736 |

The copy into the record's place costs 1 to 3 %. Sealing apart gives back 1 % for the
longest record, and costs a third more for small pieces, as each seam breaks the wide
loop. So the pass without a copy is possible, and not worth a change of `crypto`.

## The design

- **TLS takes pieces.** `write_gather` is there in our TCP, io_uring, IOCP and the
  simulated stream; RIO has none. TLS gets it with the same table of 8. It takes the
  pieces' bytes into one record and is done with them, so it needs a wait only when its
  queue is full. What its plain buffer holds from an earlier `more` goes into the record
  first.
- **HTTP/2 copies short pieces and hands long ones on.** A frame header and a slice are
  two pieces, and a table holds 8: 32 small answers, all handed on, would take 8 sends
  where one buffer goes today. So a header and a short piece are copied into the
  connection's buffer, as now, and only a long slice is a piece of its own. The border is
  measured, on a system's socket and on TLS. Where a frame is cut, its rest goes with
  `more`.
- **The counts travel with the table.** `op_table::abandon()` (`op_table.hpp:165`) keeps
  an operation's lease until the system is done, and a gather's lease holds only the
  table, not what it points to. So the table's lease gets a release function that lets go
  of the slices that it lists. Then a sender whose frame is destroyed under a write harms
  nothing.
- **TLS makes the record in TCP's ring** when its own queue is empty and the record fits
  in one piece before the ring's end; else in its queue, as today. TCP says where, TLS
  copies, seals and commits, inside one call.
  - No user's code runs meanwhile, so nothing can be held, dropped or called in between.
  - With a queue that isn't empty, the record would overtake what is sealed already.
  - A due KeyUpdate goes first, as in `write()` today. The peer's limit on a record's size
    holds as in the queue, and the pump's hooks (`sealed`, `written`) are called too.
  - When the seal fails, TCP commits nothing, TLS wipes what it copied, and the stream is
    broken for good, as today.
  - An empty send ring begins again at its front, so small answers find room.
- **Our TCP takes its send ring at the first byte, and gives it back** when all is
  acknowledged, as QUIC does. A refusal moves from the SYN to the first write, which ends
  with `no_buffer_space`: a peer sees a reset. Three places take the ring's size as 0
  without one, and must take the configured size: `copies_owned` (`tcp.hpp:683`), a
  writer's `await_ready` (`stack_streams.cpp:287`: it would wait with no wake), and
  `stays()` of 0293's step 3.
- **Bytes that exist already keep the borrowed write,** which is awaited: under TLS as a
  piece, without TLS lent to TCP when longer than a segment.

**Where a middle buffer is needed** (Claude's reading of the owner's "A middle buffer may
be needed"): where the bytes lie is each layer's choice, and nobody has to ask for one
kind.

| Case | Whose | Lives | Costs |
|---|---|---|---|
| A response's rooms: only there does waiting harm nobody | the response's | from the room to the last write below with a slice of it | the program's own write, and one copy into the record |
| The end of TCP's ring | TLS's queue | until TCP has taken it | one copy more, for one record in 16 KiB |
| A longest record (16,406 bytes sealed) against a ring of 16 KiB | TLS's queue | the same | one copy more for big answers |
| TLS over a system's socket: the kernel wants sealed bytes | TLS's queue | until the kernel has them | none: the record is made there |
| A KeyUpdate or an alert that waits, and what follows it | TLS's queue | until it is empty | one copy more, rarely |
| QUIC: plain bytes are needed for a lost packet | the stream's ring | until the acknowledgment | one copy. Keeping the slices instead would save it [?] |
| Small writes with `more` on TLS | TLS's plain buffer | until the record | one copy |

**The layer that must keep the bytes owns them** (the owner's fourth sentence in 0294).

- **TCP** keeps the sealed bytes in its ring, sends a lost segment again from there, and
  uses the memory anew after the acknowledgment. Nobody above owes them anything. A slow
  peer is back-pressure by itself: the ring stays full, then TLS's queue, then the
  response's list, and `send_room` waits.
- **QUIC: the sentence holds, for other bytes.** A lost frame goes in a new packet, sealed
  anew, so what is kept is the plain bytes. The copy into the datagram is no waste.
- **A system's socket: it doesn't hold.** The kernel keeps its own copy. With zero-copy
  sending it gives ours back by a later notice, and that pays [over about 10
  KB](https://docs.kernel.org/networking/msg_zerocopy.html).
- **The last copy, ring to frame, stays.** If the card read the ring, an acknowledgment of
  the first sending could free bytes that a second still has in the card's queue.

## Copies then

| After step | h1 TLS | h2 | h2 TLS | h3 | On Linux: h1 TLS, h2 TLS |
|---|---|---|---|---|---|
| Today | 5 | 4 | 6 | 5 | 3, 4 |
| B: TLS takes pieces | 4 | 4 | 5 | 5 | 2, 3 |
| C: HTTP/2 hands long slices on | 4 | 3 | 4 | 5 | 2, 2 |
| D: the record in TCP's ring | 3 | 3 | **3** | 5 | 2, 2 |
| E: HTTP/3 the same; the datagram made in the frame | 3 | 3 | 3 | 3 | 2, 2 |

**The 3 of step D holds only for a record that finds TLS's queue empty and room in the
ring.** In the model, whose load is mostly big bodies and slow peers, 238 records were
made in the ring and 9,056 in the queue: 2.6 %. The others have one copy more. A model of
quick peers had 25,453 against 1,480. What real load gives isn't known [?], and step D
isn't begun before it is.

## Steps, and what judges them

After 0293's step 3; each is merged alone, and measured against the one before it. Step C
hands on what a room holds, so it comes after 0294's step 1.

| Step | Files | Judged by |
|---|---|---|
| 0. The baseline: one answer of 200 bytes, 8 streams with small writes, and 200 KiB, through a `net::machine` | a benchmark in `libraries/net/web-server/`; `insn.py --by-function`; frames, records and segments are in `web_server_units_test` | it gives the share of copies, coroutines and timers, how far runs differ, and how often TLS's queue is empty at a write. **Then the marks of steps B to D are set** |
| A. TCP's send ring on demand | `tcp`, `netstack` | memory of 10,000 quiet connections; a small answer's cycles not worse; the three places and the refusal, each a test |
| B. TLS takes pieces, and has its buffers only while they hold something | `tls`, `tls-stream`, `web-host` | its mark, on 1, 128 and 8,192 connections, on Linux too. Its block stays 64 KiB unless the receive buffers (33,029 bytes) shrink by 261 |
| C. HTTP/2 hands long slices on | `http2`, `async-io` | its mark, for 8 streams; 32 small answers take no more sends than today; a stream reset, and a sender destroyed, during a write |
| D. The record in TCP's ring | `tcp`, `netstack` (`tcp6_stream` too), `network` (`counted_stream` passes it on), `tls-stream` | its mark, and the hit rate of step 0. **A `static_assert` in each composition, and a count of records made in the ring.** `footprint.py diff` +0 for an image without TLS |
| E. HTTP/3 and the UDP frame | `http3`, `quic`, `netstack`'s UDP | datagrams the same, cycles fewer. It has no design yet |

**The mark** is written here after step 0 and before the step's code: the smallest saving
in cycles of a whole answer that is worth the change, with the number of pairs, old and
new by turns, that shows it at 95 % confidence. The interval's lower end has to reach it.
A miss refuses that step alone.

Tests: a record at every offset of the ring; a KeyUpdate due at a record, and one answered
before it; a failed seal; a plain buffer that holds something; refused memory at each
place; a quiet connection that holds nothing.

## What is not known

| Question | Measurement |
|---|---|
| What share of a whole small answer are the copies, coroutines and timers? | step 0 |
| How much of the gain do warm buffers bring alone? | steps A and B |
| Would big answers do better in a ring of 32 KiB, or in shorter records? | step D: 200 KiB, with a delay to the peer |
| Can QUIC keep the slices until the acknowledgment, in place of its ring? | step E |
| When does Windows give back what RIO sent? | a send to a peer that acknowledges late |
