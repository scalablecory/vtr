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
- `quic_endpoint_churn_test`: random lives of clients, each datagram compared with a model
  that walks over all connections as the code did before.
