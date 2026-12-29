# Tens of thousands of connections: findings, numbers and the QUIC design

Scratch plan of the claim "tens of thousands of connections" (`plan/claims.md`). Step 1 is
done: nothing is repaired yet. The design below is a proposal that waits for a verdict; a
successor resumes at "Order of the work". Removed in a commit before the last report.

Numbers: Ryzen 9 5950X, WSL2, clang 20 `linux-clang`, load 0.5 to 1, without the machine
lock, so drafts, not README numbers. "Estimate" says that nobody measured it.

## What it costs today

`quic_many_bench` (`libraries/net/quic/benchmarks/`): the driver's `serve` over real
connections with a socket that never waits, ns for each datagram. Sealing the datagram,
the benchmark's own work, is 146 ns of `ping` and `unknown ID`.

| Connections | ping | wake | unknown ID | new client (Retry) |
|---|---|---|---|---|
| 10 | 683 | 323 | 347 | 10,507 |
| 100 | 1,649 | 3,202 | 1,684 | 11,814 |
| 1,000 | 39,570 | 67,420 | 53,284 | 58,920 |
| 10,000 | 326,191 | 922,885 | 494,465 | 456,913 |
| 50,000 | 2,746,413 | 9,920,763 | 4,136,002 | 3,721,076 |

With 50,000 connections the server takes some 360 datagrams a second, from all of them
together. `wake` is what each HTTP/3 answer costs that a handler finishes outside a turn.
The jump between 100 and 1,000 is the cache: the walk reads lines of each connection.

netstack, a pure ACK to a connection drawn at random (a scratch copy of its benchmark's
fixture): 95, 122, 170 and 368 ns with 10, 1,000, 10,000 and 50,000. No work grows; the
rest is cache misses.

Kernel TCP on Linux, one connection after the other, each with one request: HTTP/1.1 0.1
ms each with 2,000 and with 10,000; HTTPS 1.2 ms each with 1,000 and with 10,000. Flat
too.

### Memory of an idle connection

Resident bytes of the server, the kernel's socket buffers not counted. HTTP/1.1, HTTPS and
HTTP/2 are the slope over 10,000 real loopback connections to the Linux web host, each
after one request; HTTP/3 over 1,000 slots, which are taken and written at the start
whether a client comes or not. The 50,000 column is that slope times 50,000.

| Protocol | Each | 10,000 | 50,000 | Largest part |
|---|---|---|---|---|
| HTTP/1.1 | 11.0 KB (26.2 KB of address space) | 0.11 GB | 0.55 GB | frames and the first page of the 16 KiB receive buffer |
| HTTPS | 33.4 KB (111 KB) | 0.33 GB | 1.7 GB | 64 KiB of TLS keys and records, partly touched |
| HTTP/2 | 80.7 KB (178 KB) | 0.81 GB | 4.0 GB | 107,936 bytes of connection with 100 stream slots, partly touched |
| HTTP/3 | 360 KB (372,632 bytes taken) | 3.6 GB | 18 GB | 262,144 bytes of stream rings |

With rings and the handshake's memory on demand, HTTP/3: 56.5 KB each at 200 requests/s
over 10,000 real connections (565 MB), 56.3 KB over 40,000 at 2,000/s (2.25 GB): 46 KB of
slot, there from the start, and 11 KB of the heap.

`web::serve` over plain HTTP: 12.0 KB (10,000 connections without a request).

An HTTP/3 slot by `sizeof`: storage 325,504 (rings 262,144; sent records 26,880; CRYPTO
rings 24,576; 16 stream slots 10,368; ACK-only records 1,536), `quic::connection` 26,960
(each `packet_key` 2,592), TLS session 17,072, four closed records 3,072, and 976 for the
`http3::server_connection`, which is apart.

## The table

"Ours" merges at once; "QUIC" and "theirs" are the Linux lead's.

| Place | What runs | How often | Cost with N connections | Verdict |
|---|---|---|---|---|
| quic `endpoint::receive` | `owns_cid` of each slot, then of each closed record | datagram | O(N) | repair (QUIC): one table |
| the same | a second walk by address for a stateless reset | short header with an unknown ID | O(N), and one client with many connections on one port makes each of them check the token | repair: table by token |
| the same | count free slots, find one, `retire_closing`, evict | first Initial | O(N) up to four times | repair: lists and counts |
| quic `driver::serve` | state and `next_timeout` of each slot | every turn | O(N), 2.7 ms at 50,000 | repair: timer queue |
| the same | handler and send loop of **every** connection after any wait that ended without a datagram | each timer, each `wake()` | O(N), 9.9 ms at 50,000 | repair: list of those that are ready |
| http3 `on_turn` | `sweep`, `live_of`, `free_dead` | turn | O(N) each: a wake is O(N^2) | repair: pointer from the connection |
| http3 `wake()` | wakes all, from each awaited or streamed answer | answer | O(N) turns | repair: wake one connection |
| http3 stall and idle bound | one timer for all, whose firing turns all | each stall or idle deadline | O(N) | repair: a node for each session |
| http3 `free_session`, `from_address` | list walks | close; connect with a limit for each address | O(N) | repair: double links; count by address |
| http3 `slots_ended` | walk to the first open slot | each close during a stop | O(N^2) for the stop | repair: a count |
| web-host `h3_handshakes::find` | walk over records | turn, with the event log | O(N) | repair: by the slot's number |
| web-host `h3_service::reserve` | one block for all slots and records | start | 18.6 GB for 50,000 | repair: slots on demand |
| **net-linux** (ours): descriptors | soft limit 1024 is left as it is | accept | connection 1,019 is accepted by the kernel and never answered (seen with `porch_lamp`) | repair |
| **net-linux, net-windows** (ours): backlog 128 | the kernel's queue | burst of connects | the SYN after it is dropped, 1 s for that client | repair: the system's most |
| web-host Linux: backlog 128 | the same | the same | the same | finding, theirs |
| web-server, http, http2 | nothing walks connections for a request | | O(1) | leave |
| web-server's stop | cancels each connection | once | O(N), needed; not measured | leave, named |
| netstack segment, SYN, TIME-WAIT, timers, ports | hash index, lists, heap | segment | O(1), O(log N) | leave |
| netstack `stats()` | each connection | each `/stats` | 1.3 ms at 50,000 | leave, named |
| netstack: MTU change, address lost, listener closed | each connection | rare | O(N), as `stats()` by estimate | leave, named |
| netstack `retry_blocked_output` | each blocked connection | 1 to 64 ms apart | O(blocked) | leave |
| netstack outgoing port | up to 16,384 tries | connect, when nearly all ports to one peer are taken | bounded | leave |
| netstack fixed tables | ARP 16, IPv6 neighbors 8, destinations 8, path MTUs 8 | packet to an on-link host | more on-link clients than entries: each answer waits for a new resolution | finding, theirs |
| netstack `udp_queue` 8 | datagrams waiting on one UDP socket, QUIC's only one | burst | the ninth is lost | finding, theirs |
| images: `connections = 32` | | | a default, set when the image is built | finding, theirs |
| timer heap (executor) | re-arm 40 ns, pop 75 ns with 50,000 | timer | one pop in many takes 0.7 ms (all timers armed, none popped yet) | leave, named |
| uring's tables | doubling | rare | a copy of the table | leave |
| http2 connection | 100 stream slots at once | connect | 108 KB | finding, theirs: slots on demand |
| TLS over TCP | record buffers kept while idle | connect | 64 KB | finding, theirs: give them back while idle |

Not read to the end: `rio`'s walk over its registered regions, `tls-stream`'s inside.

## Design for QUIC

### 1. From a datagram to its connection

One open-addressed table in the endpoint, `cid_table`: buckets of 8 bytes (32 bits of
hash, 32 bits of reference), at most half full, removal by shifting back, as netstack's
index. The hash is SipHash-1-3 over the ID and its length, under a key drawn from the
endpoint's entropy. A bucket whose tag agrees is confirmed by the connection itself
(`owns_cid`), so a collision of hashes never routes wrongly. It holds each live ID that we
issued, the client's first DCID until the handshake is confirmed, and the IDs of closed
records (another kind of reference).

The alternative is IDs that carry the place: slot number and check, encrypted.

| | Seeded hash | Our IDs carry the place |
|---|---|---|
| On the wire | nothing changes: 8 random bytes | another form; RFC 9000 5.1 forbids what lets an observer link IDs, so it must be a block cipher |
| Client's first DCID (its choice) | same table | needs a table anyway, and so do closed records |
| Cost | SipHash and one bucket's line, then the connection | a decryption, then the connection |
| Memory | 8 bytes a bucket, 9 IDs at most: 1 KB of buckets for 4 connections, 8.4 MB for 50,000 (168 bytes each) | none for our IDs |
| Attacker invents IDs | one probe, nothing of a connection is read; cannot aim at one chain without the key | a check of 32 bits passes once in 4 billion, then `owns_cid` refuses |
| Attacker learns | nothing | nothing while the key holds; slot numbers and load if it leaks |

The hash is chosen: one mechanism instead of two, and the wire stays as it is. The saving
of the other is one cache miss.

- **Who tells the table.** `connection` gets one pointer to an interface of the endpoint's
  (`id added`, `id removed`), null for a client. Called at `accept`, `issue_cid`, a
  RETIRE, the confirmation, `reset` and `finish`.
- **Same ID twice.** A client may choose a DCID that is already somebody's: then it is
  routed there, as today, and never replaces an entry. An ID that we draw and that is
  taken is drawn again (today nobody looks).
- **Growth.** Doubling 1,000,000 buckets at once is a pause of milliseconds (estimate), so
  it grows step by step: each insertion moves 16 buckets of the old table, a lookup asks
  both.
- **No memory for it.** `issue_cid` issues none, and the peer has fewer IDs; `accept`
  refuses the client with CONNECTION_REFUSED, as for no slot.

### 2. Stateless reset of a client

A client gives us a token only in NEW_CONNECTION_ID (its transport parameters may hold
none), and only a token of an ID that we have used counts (10.3.1). So the token of each
used peer ID goes into the same table, hashed with another first word. Most connections
have none. A short header with an unknown ID is looked up once by its last 16 bytes; a hit
is confirmed by the connection, which compares in constant time and checks the address.
The keyed hash gives no useful timing of the token (10.3.1 allows a keyed transformation).

### 3. Slots, free, unvalidated, closing

Each slot has a record of the endpoint's: its connection, state as filed, two links, a
timer node (32 bytes), 72 bytes in all (estimate). A slot is on exactly one list: free
(last in, first out: warm), unvalidated handshakes (oldest first, the one evicted),
closing (oldest first), or none. The endpoint files it anew after each call that it makes
and each turn of the driver, by comparing one state. Counts replace the walks. Which
closing connection gives up its slot changes from the one that ends first to the one that
began first; its record keeps its own end, so the answers do not change.

Closed records: free list, a timer queue by their end, their IDs in the table.

### 4. Timers and turns

`time::timer_queue`, the executor's own structure, one in the endpoint; the driver keeps
its one executor timer, set to the queue's `next()`. A slot is armed again after its turn
when `next_timeout()` changed (40 ns). A list of ready slots replaces `all`: a datagram's
connection, those whose timer is due, those woken. Each gets one turn, in order. At most
64 turns go between two looks at the socket, so that many due timers do not stop the
receiving.

`driver::wake(connection&)` is new, for who writes or closes outside a turn. `wake()`
stays as it is: everybody's turn (a stop needs it).

Every wake-up that is missed now hangs a connection, where the old walk repaired it by
chance. That is the design's main risk. The test against it: an "audit" in the tests and
under `VTR_DEBUG_CHECKS` walks all slots after each turn and compares list, timer and
table with what the connections say.

### 5. Growing

The endpoint takes, beside today's span of slots (which stays, for images and all
callers), a source: `make(index)`, `give(index)` and a limit set at run time, by default
none. A slot is made when no free one is there, at an address that stays; one spare is
kept, others go back when they close. No memory is a refusal, as today. References are
32-bit slot numbers through a directory of chunks that never moves. `tls_factory` keeps
its index.

The limit against strangers stays the Retry: with a source, `retry_reserve` counts slots
left under the limit, and a second bound, unvalidated handshakes at once (256 by default,
estimate), asks for a Retry past it, else invented Initials would fill the memory. That
sends a Retry at another moment than today, not another form of one: **to be allowed by
the lead**.

### 6. Memory while idle

In this order, each a commit:

1. Stream rings come from a pool with the first byte and go back when empty. The credit we
   advertised stays: a datagram that finds no buffer is dropped whole and unacknowledged,
   so the client sends it again. Saves 262 KB.
2. What only the handshake needs (Initial and Handshake records, CRYPTO rings) is one
   block, given back at the confirmation: 33 KB with the later 8 KB ring on demand. The
   TLS session goes with it (17 KB); later CRYPTO data from a client is an error that
   needs no session.
3. The 1-RTT sent records in pieces of 8 from the pool: 18 KB.
4. The keys of dead levels out of `connection`: some 10 KB (estimate).

What stays is about 40 KB after 1 to 3 and 30 KB after 4 (estimates from `sizeof`): 0.4 GB
and 2 GB for 10,000 and 50,000, instead of 3.6 and 18. That is between HTTPS and HTTP/2.

### 6a. Rings and the handshake's memory on demand, in detail

`connection_memory` gets two pools, both or neither. Neither: today's fixed storage, as it
is. With them (`lean_connection_storage`), a stream has a ring only while bytes lie in it,
and the memory of the handshake is one buffer.

- **A frame without a ring is skipped** (decision 0287, items 11 and 12): each frame takes
  its ring when it is applied, after every rule that could end the connection. The rest of
  its packet counts, and the packet is not acknowledged, so all of it comes again.
- **No standstill** (decision 0287, item 13): when a ring is missing, the connection whose
  ring has gone longest without progress gives way, after `config::ring_timeout` (10 s).
  Who waits is never closed for it. `connection_pools` keeps the holders in a timer queue
  by a time that may be too early, never too late, and sets it right when it is up. Fixed
  storage has none of this. A packet with a skipped frame feeds the idle timeout. A write
  that gets no ring says so at once (`stream_error::no_memory`): HTTP/3 resets that
  request.
- **One limit for all bytes.** Both pools are the program's: `paged_buffer_pool` over
  `alloc::limited` is the limit for all connections together. The header says so.
- **When each part of the handshake ends.** Initial keys and records: the first Handshake
  packet, received (server) or sent (client). Handshake keys and records: the handshake
  confirmed (server: the client's Finished; client: HANDSHAKE_DONE). The buffer goes when
  both have ended, or the connection is closed. A late Handshake packet finds no keys and is
  dropped, as today. Tickets are CRYPTO bytes of the 1-RTT level, which has its ring from
  the streams' pool: until the last byte is acknowledged, sent again as long as it is lost.
  A client takes one for a ticket that arrives, for as long as TLS has not read it. The TLS
  session of a server goes when the handshake is complete, told to the factory by the
  endpoint outside every call of the session; CRYPTO bytes from a client after that are
  `unexpected_message`, which needs no session. A client keeps its session. The read key of
  the phase before a key update lies in a ring too, for three PTOs; without one, late
  packets of that phase are lost.
- **The price** of taking and giving back: counted with `insn.py` for a small request before
  and after. If it shows, the connection keeps one empty ring until its next turn ends.

### 7. HTTP/3 and the web host

The session is reached by a pointer in `connection` (8 bytes, for its user), its list is
doubly linked, stall and idle bounds are a node for each session in a `timer_queue`,
answers wake their own connection, a stop counts open connections. The count by address,
only with that limit set, is a small table with the same hash. `h3_handshakes` takes its
record by the slot's number.

### What a small image pays

hello-web, 4 connections:

| | Today | After |
|---|---|---|
| Taken at the start | 1,490,528 bytes | with a source: nothing until a client comes |
| Four connections, idle | 1,490,528 | about 160 KB (estimate) |
| Four connections, busy | 1,490,528 | at most that and 2 KB of table, lists and timers |
| Code, image with HTTP/3 | | 3 to 5 KB more (estimate; `footprint.py diff` at the first build, before anything else) |
| Code and memory, image without HTTP/3 | | 0: `quic` is not linked |

If the code is over 5 KB, growing slots become a template choice, and the fixed span has
none of it.

## Who can hurt it: tests to write first

| Event | Known today | After | Test |
|---|---|---|---|
| Flood of invented IDs | walk twice | one probe, at most 16 resets in 100 ms | 100,000 of them with 10,000 live: steps counted |
| IDs chosen to collide | none | key unknown | table with a weak hash planted: chains correct, only slow |
| Flood of Initials from invented addresses | Retry when slots run short | the bound of unvalidated ones | memory stays under the bound |
| One client, many connections on a port, junk | each checks the token | one lookup | steps counted |
| Table, slot or buffer without memory | cannot happen | refusal, fewer IDs, datagram dropped | failing source at each step |
| Slot used again while a task of the old one runs | session outlives | generation beside the pointer | the churn test |
| Peer retires an ID while datagrams to it are under way | dropped, or reset sent | same | churn test |
| Timer due, wake and datagram in one turn | `all` | one turn each | the audit |
| Stop with 10,000 open | O(N^2) | one turn each | steps counted |

The plain model (today's walks, kept as test code) is the first commit: connect, migrate,
new IDs, retire, close, reuse in random order of fixed seeds, the model and the endpoint
asked the same. `cid_table` alone has its own.

## Order of the work

1. Ours: `net-linux` takes the backlog the system allows and raises the soft descriptor
   limit to the hard one at its first `listen`; `net-windows` the backlog. Raising is a
   change for the whole process, which its child processes inherit: the README says so.
2. QUIC: model and table; lists; timers and ready list; `wake(connection&)`.
3. HTTP/3 and `h3_handshakes`; then the benchmark again.
4. Growing slots; then memory 1 to 4.
5. Patches in `plan/reviews/` for the lines marked "finding, theirs".

## The run at 10,000 and 40,000 in the quiet window

The server is `hello_web` as it ships (one thread, one UDP socket), no longer a trial
program. Both programs run in a network namespace of their own: its ports are 1024 to
65535, so 40,000 clients fit on one address, and no setting of the machine changes. The
script `shipped.py` is a scratch file of this work's worker; tried with 20 connections. It
stops both programs when they take over 16 GB or less than 6 GB stay available.

Before the window, on main: `tools/check.py build -p linux-clang hello_web,load`. In it,
from the checkout, with the server on one core and the tool on four others:

```sh
export SERVER_CPUS=0 TOOL_CPUS=2,4,6,8
run="unshare -Urn python3 -u shipped.py $PWD"
$run 100 10 --threads=4 --runs=3 --warm-up=5 --rate=2000     # 1.5 min, to compare with
$run 10000 10 --threads=4 --runs=3 --warm-up=10 --rate=2000  # 2 min
$run 10000 10 --threads=4 --runs=3 --warm-up=10              # 2 min, as busy as it gets
$run 40000 20 --threads=4 --runs=3 --warm-up=10 --rate=2000  # 3 min, some 7 GB
$run 40000 20 --threads=4 --runs=3 --warm-up=10              # 3 min, some 7 GB
```

12 minutes in all, up to 15 when a warm-up takes its longest. The minutes are worked out
from the runs of the trial server on 4 threads: 10,000 connections were there after 8 s,
40,000 after 33 s, and each run waits 35 s at its end, past the idle limit of 30 s, to see
what the server gives back.

What each run has to show: every connection answered and none refused; the time at 40,000
beside that at 100; the memory before, at its peak and after; the datagrams that the
socket had no room for. The third and fifth will show those (41 requests of 10,000
connections without an answer before, phase 16), which is a known limit of one socket.

It says nothing about HTTP/1.1 and HTTP/2 with so many: `hello_web` serves 32 connections
of TCP at once, which is `web::connection_limit`'s default and one of the numbers that
have to go.

Questions for the lead: the bound of unvalidated handshakes (section 5: more Retries than
today); whether raising the descriptor limit may be `net-linux`'s, as the default.
