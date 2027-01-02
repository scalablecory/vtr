# 0287: A QUIC server of many connections

- Status: proposed
- Date: 2026-12-28
- Phase: 12r
- Governs: `libraries/net/quic/`

## Context

The owner on 2026-12-28: "the server code in vtr needs to be ready to support tens of
thousands of concurrent connections". The choices below are Claude's.

An endpoint (decision 0063) walked over all its slots for each datagram, each turn of its
driver and each new client. With 50,000 connections the endpoint and the driver needed
2.7 ms for one received PING, so a server could take some 360 datagrams a second.

What the peer sees may not change: no packet has another form.

## Alternatives

**How a datagram finds its connection.**

- IDs that carry the slot's number. No index for our own IDs; but RFC 9000 5.1 forbids an
  ID from which an observer can tell that it belongs with another, so the number must be
  encrypted, and the client's first ID and the closed connections need an index anyway.
- An index by a keyed hash of the ID (chosen). One mechanism for all of them, and the IDs
  stay random bytes. It costs one cache miss more, and 16 to 32 bytes for each ID.

**What kind of index.** Chains need an allocation for each ID. A table in no order needs
marks for what was removed, or moves entries, and took over 4 ms to double at 260,000
entries. A table kept in the order of the hashes doubles in one pass from front to back,
0.9 ms for 262,144 entries (chosen). A table that grows a little with each insertion
never pauses, and asks two tables at each lookup; it was not needed.

**Who keeps what the endpoint knows of a connection.** A second array beside the slots
needs its own memory and a way from a connection to its entry. A record inside the
connection (chosen) needs neither. A client's connection pays its 88 bytes too, of 27 KB.

**What a packet does that finds no ring for one of its frames.** To drop it whole is the
simplest to say, and needs a look through each packet before its first frame counts. But
a client's repeats carry the bytes of several streams, so the frame that would fill a gap
is dropped for want of another stream's ring, and clients lock each other out. Item 11 was
chosen; the evidence has both.

## Decision

- **1. One index for all that finds a connection.** Every ID that a server's connection
  has issued and not retired, its client's first one until the handshake is confirmed, the
  reset tokens of the client's IDs that it has used, and the IDs of the closed
  connections' records. The hash is SipHash-1-3 under a key derived from the endpoint's
  static key; the connection confirms each hit, so equal hashes never route wrongly.
- **2. The connection tells.** It says when a name of it begins and ends and when its
  state changes (`detail::seat_owner`). Who drives a connection by hand tells the endpoint
  nothing.
- **3. A drawn ID that is somebody's already is drawn again.** A client's choice never
  takes the place of another's.
- **4. One token finds eight connections at most.** RFC 9000 10.3 asks for one that is
  hard to guess for each connection ID. A client that gives the same for all would make a
  long run of equal hashes, through which others' datagrams go. The rest of its
  connections end by their idle timeout.
- **5. Without memory** for a new client's IDs it is refused as for want of a slot. An
  existing connection issues fewer spare IDs, and the rest when a later datagram finds
  memory. A closed connection's record forgets the ID.
- **6. A connection has a turn when something happened to it:** a datagram, its timer, or
  `driver::wake(connection)`. `driver::wake()` still gives one to all. A writer from
  outside a turn that wakes nobody waits for the connection's next turn; until now any
  timer of any connection sent such bytes by accident. A datagram's connection is next.
  Then a woken one and one whose timer is due go by turns, so neither kind waits for all
  of the other: a connection that is woken at each of its turns would else keep every
  timer from its own.
- **7. The socket is looked at after 64 turns,** and after two turns when a datagram was
  there. Two, because one is the datagram's own connection's and one makes the number of
  waiting turns sink.
- **8. Nobody waits for one client's trouble.** A connection that finds no buffer keeps
  its turn, and all are tried again after 1 ms, doubling to 16 ms, since the buffers are
  everybody's. A datagram that cannot be sent for another reason is lost, and only its own
  connection's timers repeat it: a client without a route, or an ICMP message that a
  stranger made up, must not stop the server.

Items 5 and 11 to 14 hold no longer: a program ends when memory does (decision 0295), and
a connection takes each stream's and each packet's record from a pool, so there is no
number of them to run out of
([the plan](../../plan/adhoc/phase-16-quic-streams.md)).

- **11. Without a ring a frame is skipped, not its packet.** With memory on demand
  (`lean_connection_storage`) a STREAM or CRYPTO frame whose bytes find no ring is judged
  by every rule first (direction, limits, windows, final size), then left out, and counts
  for nothing. The packet's other frames count. The packet is not acknowledged, so the
  peer sends all of it again in another, and what counted before does nothing the second
  time. No copy of the first packet is processed (RFC 9000 12.3): its number is below what
  the space accepts. This is also what happens to a fragment with one gap too many. Such
  a packet was received and is authentic, so it starts the idle time anew and may update
  the keys.
- **12. Bytes behind a gap do not take the last free ring.** They hold their ring until
  the gap is filled. If all rings waited so, the packets that fill the gaps, whose other
  frames need a ring too, would find none.
- **13. Who holds a ring without progress gives way to who needs one.** While there are
  rings nobody has to give one up, however slow. When one is missing, the connection whose
  ring has gone longest without progress is closed with INTERNAL_ERROR, if that is
  `config::ring_timeout` (10 s) or more, and its rings go back at once. Progress is a byte
  in order received, one read or one acknowledged; a repeat or a byte behind a gap is
  none. A connection that only waits is never closed for it, and one that asks does not
  give way to itself. The rings are shared through `connection_pools`, which keeps the
  holders in order of that time; an ask looks at eight of them at most. A connection is in
  that order from its first ring to its last, so those that hold nothing, nearly all of a
  large server's, hide nobody. The larger rings of `config::send_rings` count like the
  others, since they take the same memory. Two of them stay with their own pool when all
  come back, so the first connection that ends for them may bring no ring yet; the next
  ask ends the next one.
  - One byte in order every nine seconds renews a ring for ever. That is accepted: a
    phone on a bad link looks the same, and a rate below which a client is ended is a
    number that nobody could choose for all. A least rate that a program may set is left
    for later.
  - The connection that ends can be one whose own program has not read for ten seconds,
    though its client did nothing wrong. To the others it is the same ring. A program that
    must wait longer reads the bytes first and keeps them itself.
  - A long download whose user pauses it is such a client: while the pool is dry it ends
    after ten seconds, before the 30 s after which the web host ends a response that makes
    no progress. With rings free it has those 30 s.
- **15. A handshake that finds no memory is treated as one that finds no slot.** The
  buffers of the handshakes and the TLS sessions can have a limit of their own, and
  invented Initials would fill it while slots are free. So a client that has not proved
  its address gets a Retry then, and one that has takes the memory of the oldest handshake
  that has not. It is refused only when there is no such one, or when its handshake fails
  for another reason than memory. There is no limit for each address: one real address can
  fill that memory with handshakes it does not finish, for `handshake_timeout` (10 s) each
  time.
- **14. A connection has three small rings of its own** (256 bytes each) for the one-way
  streams that it opens: for a few bytes always, and for more, in pieces, when the pool is
  dry. HTTP/3's control stream and QPACK's two are such streams, and it must close the
  connection when it cannot write to them, with every answer under way.

Not built, and proposed with it:

- **9. Slots on demand.** A slot is made when a client comes and none is free, at an
  address that stays, and there is no limit where nobody set one. The number of handshakes
  whose client's address is not proven has a limit that the program can set; past it a new
  client is asked for a Retry, so invented Initials cannot fill the memory.
- **10. Several cores.** A datagram for another core's connection is told by one masked
  byte of the ID, asked for only when the core's own index does not know the ID.

## Consequences

- A wake that is missing now leaves a connection standing, where the walk repaired it by
  chance. `endpoint::consistent` compares the index, the lists and the timers with what
  the connections say, and the tests ask it after each datagram.
- An image that serves HTTP/3 has 8.4 KB more code on x86-64 and 8.2 KB on aarch64; one
  that does not has none.
- Items 11 to 15, and the repairs made with them, add 17.4 KB to the file of such an image
  on x86-64 (hello_web, 13.4 KB of it code). A small request over
  the in-memory link takes 328,257 instructions instead of 327,733 with fixed storage,
  both ends counted, and 329,651 with memory on demand.
- A program without a `connection_pools` links none of what works on pools. It pays 1.5 KB
  of code (`quic_first`, Clang 20) for the places in `connection` that ask whether there
  are any, each a test and a call. Only a second class of connection would save them.
- Which closing connection gives its slot to a new client is now the one that began to
  close first, not the one that ends first. Its record keeps its own end.
- With 524,288 entries (58,000 connections with nine IDs each) the next doubling is 1.8 ms
  in one piece. A server on several cores has an index on each. Where a pause of that size
  matters, growing step by step is the change to make.
- Until item 9 a server's memory is that of all its slots from the start.

## Evidence

- `libraries/net/quic/benchmarks/quic_many_bench.cpp`, on an AMD Ryzen 9 5950X under WSL2,
  Clang 20, nanoseconds for a received PING at 10, 10,000 and 50,000 connections: 683,
  326,191 and 2,746,413 before (load average 1.6); 622, 1,404 and 1,395 after (load average
  8.9, so the last two are noisy). The other
  operations are in the README of `quic`. It is one operation in a benchmark, no server
  with real clients.
- Items 11 and 12: 20 clients on the simulated link, each with streams of 1,000 to 11,000
  bytes both ways, whose server connections share one pool of rings. Clients that got all
  their bytes; the others were closed:

  | Rings | Loss | Packet dropped whole | Item 11 alone | Items 11 and 12 |
  |---|---|---|---|---|
  | 4 | none | 11 | 6 | 20 |
  | 4 | 5 % | 1 | 11 | 20 |
  | 8 | none | 12 | 20 | 20 |
  | 8 | 5 % | 20 | 20 | 20 |
  | 16, 32 | both | 20 | 20 | 20 |

  With all items, in 16 other worlds of 4 to 7 rings for each loss: without loss and at 5 %
  all 320 clients got their bytes, at 20 % 312. The other 8 ended with an error and none
  hung: 2 gave way by item 13 after 18 s, 6 ended by their idle timeout, and both sides
  were closed after 68.3 s at the latest. With 20 or 40 rings none ended. While there is no
  ring a client's repeats come at doubling distances, so after it one lost answer is enough
  for the 30 s of the idle timeout.
- Item 13: the same 20 clients (`quic_shared_rings_test`), beside one that has a byte
  behind a gap on each of 12 streams and so holds all rings but the last, for at most two
  minutes. Clients that got all their bytes, and when the last one had them:

  | Rings | Loss | Nobody gives way | Item 13 |
  |---|---|---|---|
  | 4 | none | 10 | 16 |
  | 4 | 5 % | 13 | 20, 30.8 s |
  | 4 | 20 % | 4 | 11 |
  | 8 | none | 10 | 20, 26.8 s |
  | 8 | 5 % | 13 | 20, 30.8 s |
  | 8 | 20 % | 4 | 13 |

  At 16 rings such a client cannot take them all, and all 20 are done within 2 s. Those
  that failed had waited until their own idle timeout of 30 s: a client's repeats come
  ever later, and nothing that the server lacks a ring for is acknowledged.
- Resident memory of an HTTP/3 server over loopback, `lean_connection_storage<16, 64>`,
  each request a 23-byte answer, Clang 20 on the same machine, other builds beside it (so
  its times are left out). With `connection_storage` 10,000 connections took 3.6 GB.

  | Connections | Slots alone | At 2,000 requests/s | As busy as it gets |
  |---|---|---|---|
  | 10,000 | 458.5 MB | 571.5 MB | 616.1 MB |
  | 40,000, on two addresses | 1,820.3 MB | 2,250.9 MB | not run |

  A connection is 46 KB of slot and 11 KB that HTTP/3 takes for it. No client was refused.
  In the busy run the kernel threw away 217,295 datagrams, and one connection of the
  10,000 had no answer in its 14 s. Such a run again, for 12 s with the state of both sides
  printed: 41 requests without an answer at the end, 40 with `connection_storage`, because
  the kernel had dropped their datagrams and the repeats come at doubling distances. With
  the same connections on two sockets every request was answered, in 756 ms at most.
- `quic_endpoint_churn_test`: random lives of clients, each datagram compared with a model
  that walks over all connections as the code did before.
