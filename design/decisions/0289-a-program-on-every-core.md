# 0289: A program on every core: one thread accepts, and gives to the core that has the fewest

- Status: proposed
- Date: 2026-12-28
- Phase: 12r (batches 7 and 8)
- Governs: `libraries/core/sync/`, `libraries/net/network/`,
  `libraries/net/network-testing/`, `libraries/net/http2/`, `libraries/net/http3/`,
  `libraries/net/web-server/`, `libraries/net/netstack/`, `libraries/net/net-config/`,
  `libraries/net/net-config-testing/`, `hal/linux/net-linux/`, `hal/windows/net-windows/`,
  `hal/windows/iocp/`, `hal/hyperv-board/`, `platforms/x86_64-uefi/`,
  `platforms/aarch64-uefi/`, `examples/every-core/`

## Context

`net::run` has one core, and so has `web::serve`. Decision 0285 item 9 asks for the
ordinary server on every core of the machine: on Linux and Windows now, on Hyper-V
without an operating system later. The owner: "it is OK for the caller to need to do
something a little extra to get the maximum performance, but we must still make those
APIs well-designed and easy to use".

The owner, 2026-12-29: "For the Multithreaded servers: I want to make sure these are
still just a single TCP/QUIC port and not like running 4 completely isolated servers".
Claude's reading: a visitor finds one port, over TCP and over QUIC, and no answer depends
on the core that was reached. Items 16 to 18 keep that for TCP. For HTTP/3 it is the
measure: each core may have a socket of its own at that port as long as nobody outside can
tell, a client whose address changes included.

Decision 0029 has one executor for each core and no work that moves. Its items 1, 9 and
10 say how a hosted program does that: threads bound to processors, one for each physical
core, and a listening socket with `SO_REUSEPORT` for each. This record keeps the first
part and changes these three.

What was measured first, on 2026-12-28: Ryzen 9 5950X under WSL2, 4 threads allowed, other
programs running (load 2 to 7). These are shapes, not speeds. The programs are not in the
tree. "Fullest" is the core with the most connections, over the mean.

| Who gets a connection on Linux | 64 connections, 16 cores: fullest | 1,024, 16 | One connection, while a core computes for 100 ms |
| --- | --- | --- | --- |
| a listener for each core (`SO_REUSEPORT`) | 1.75 to 2.0 | 1.25 | waits when the kernel's hash picks that core (of 64 connections, 9 to 21 had not been taken after 50 ms) |
| one listener, every core's ring accepts on it | 1.25 to 2.25; with 4 cores one took all 64 in 2 of 5 runs | 1.06 to 1.28 | waited 92 to 96 ms (median), 60 of 60 times |
| one thread that only accepts, and counts | 1.0 | 1.0 | taken after 0.2 to 4 ms (3 tries) |

A server's hard case is not a million short connections. It is a few dozen long ones,
each with many requests, where a core with twice its share answers at half the speed.

## Alternatives

- **A listener for each core (`SO_REUSEPORT`),** as 0029 item 10 has it. The kernel
  divides by a hash, so few connections come out unequal, and one waits behind a core that
  computes while others sleep. Windows has nothing like it for TCP. Turned down by the
  table. It remains the way to a second accepting thread, if one is ever too slow.
- **One listener on which every core accepts.** The kernel tells the ring that asked
  first, and nobody else. Turned down by the table.
- **The cores hand connections on to each other.** The first design. It skewed a burst,
  and needed each core to know what others had been promised.
- **Work stealing,** as Tokio has. It moves tasks, so every frame, timer and stream would
  be made for several threads, and every program would need `Send`. 0029's alternative B
  stays out.
- **A program that captures what the cores share,** as `net::run` allows. Simple to
  write, and a race for whoever forgets. Turned down for item 2.

## Decision

The program:

- **1.** `net::run_on_every_core(program, shared...)` runs the program once on each core,
  on a thread of its own with a network and a loop of its own, and returns when all have
  ended. When one throws, the others are stopped and the call throws the same.
  `net::at_most{n}` before the program takes fewer cores.
- **2.** The program captures nothing; what the cores share is given to the call, which
  looks at the types. Those made for threads pass (`sync::guarded`, `std::atomic`, a type
  with the member type `shared_by_threads`), and what is `const` or made in the call. Any
  other does not compile, and the message names what to write.
- **3.** `net::one_each<T>(...)` makes a T on each core from its network and these
  arguments. It needs no lock, because no other thread comes there. The T outlives the
  program and all that was spawned on its loop. It starts nothing itself that goes on: its
  destructor could not wait for that, so the program does it, in `exec::with_scope`.
- **4.** `sync::guarded<T>` is an object that several threads use one at a time, only
  inside `with(function)`. It gives values out, no references.
- **5.** `net.core()` has `index()`, `count()`, `first()`, `share_of(whole)`, `stop()` and
  `end_all()`. A number that a person writes is the whole program's: a pool takes
  `share_of` of it.
- **6.** What the types do not show (a global variable, a pointer in a `const` object, a
  `mutable` member, a lambda's capture by reference) stands in the guide beside the first
  program. A pointer or view in a standard container or tuple is seen, and refused.

Who gets a connection:

- **7.** One thread does nothing but accept, and gives each connection to the core that
  has the fewest over all ports. It knows what it gave; each core counts what has ended.
  The same code serves Linux and Windows. On Windows the accepting thread's listener
  belongs to no completion port, so a connection can be attached to the port of any core.
- **8.** What a core has not taken by the second look, 1 to 2 ms, goes to one whose loop
  sleeps. A core that was woken and that its system has not let run yet does not compute:
  it keeps its connections for 16 looks more. On a busy machine all cores wake late, and
  without this rule connections went round and ended unequal. A core that sleeps without
  an accept at a port has enough to do: it is passed over there while another accepts.
- **9.** Each core has room for 1024 connections at a port. When all are full the thread
  stops accepting, and the system's queue holds the rest.
- **10.** A connection that was accepted is served, or closed with a count and a line. A
  port that is closed stays in memory until the run ends, because its last streams still
  count in it. No program begins before every core has its thread. A port that cannot be
  opened, for want of memory too, throws on every core that asks for it; the accepting
  thread, which could tell nobody, asks for no memory.
- **11.** With one core there is no thread, no ring and no bell: the listener is the
  system's own.
- **12.** Open connections do not move (0029 item 10's first sentence stands).

The web server on it:

- **16.** `web::serve` is called on each core with the same options, as any program is,
  and the servers at one port find each other (`net::together`). There is no option for
  it: a program changes from one core to all by its call of `net::run_on_every_core`
  alone.
- **17.** To its clients and to the person at the console it is one server. `web::limits`
  is that of all cores. The first core makes the key and the password, the others take
  them, and one core has the name. A line comes once, and the ends are summed.
- **18.** An object that a core made for itself is refused, for a client would see that of
  the core which it happened to reach. The compiler refuses it where the call has no
  `one_each`; otherwise the start does, by the object's address and with its type's name,
  on one core too, so that it does not depend on the machine where it is tried.
- **19.** A `serve` that is stopped on one core by its own program ends there alone, and a
  line says that others may still serve, and whether the server's name is gone with it;
  `net.core().end_all()` ends all. The alternative, that
  one core's end ends the server of all, was built and taken out: a core that then serves
  something else at the port meets others that have not left, and one that comes late
  takes an old end for that of a new server. It would need rounds: the n-th `serve` at an
  address on one core belongs to the n-th on the others.
- **20.** What belongs to one core is refused inside of a `sync::guarded` too, for its
  core uses it without the guard: a request's arena, a buffer, a stop token, a part of a
  network. The type says so (`for_one_core`), and it is found in templates and in plain
  structs. In a class with a constructor or private members nothing can be seen, which the
  guide says.
- **21.** What the program gives to be called, as `web::tells`, is called by one core at a
  time, whatever port it serves.

HTTP/2 on it, with the option `web::h2`:

- **22.** The table of routes and the handlers stay as they are. Over https the client
  chooses in the handshake; without it the first bytes of a connection tell, for clients
  that begin with HTTP/2 (RFC 9113 3.3). `Upgrade: h2c` is not taken up, which 3.1 of the
  RFC took away. A program without the option links nothing of HTTP/2.
- **23.** What `web::serve` counts, guards and tells is of each request, and no longer of
  its connection: `limits::requests` counts sixty requests on one connection as sixty, a
  password lets in the request that has it, and a failure is told by its own request.
- **24.** `limits::requests_per_connection` is told to the client, which holds more back.
  Without it nothing bounds them that nobody configured, but for the places a connection
  has room for. The guide says what that means for a server that is open to everybody.
  What counts is the handlers that run: a client that takes its requests back does not get
  room for others before those handlers have ended. The others wait for that, 100 ms at
  most, and are refused then.
- **26.** `times::head` holds over HTTP/2 for the client's first settings and for each
  head to its last part, and its end is the connection's: what comes behind a head that is
  not whole cannot be read. Only the time in which the server waits for the client counts,
  not that in which it sends. A connection that gets no memory for a frame stops its
  handlers, waits for them and ends. The program goes on.
- **25.** The end has two signals. At the first a connection says with GOAWAY that it
  takes no more, event streams stop, and other requests are answered. After
  `times::last_answers` the second one stops their handlers and ends the connection's
  reads and writes, so that a client which takes its answer a byte at a time cannot hold
  the server.

HTTP/3 with the option `web::h3`:

- **27.** It is served beside the versions over TCP, never alone: at the UDP port of the
  same number, with the certificate of `web::https`, and each answer over TCP names it
  (`Alt-Svc`, for an hour). Who finds no way through UDP, or no place, still has a server.
  So a refusal there is short: the endpoint's, without a page.
- **28.** Limits, times, password, refusals, lines and the end are those of the other
  versions, and connections and requests of all count together. A request has a handler
  object of its own (`http3`'s `for_one`), as over HTTP/2.
- **29.** The places of its connections are taken as clients come, and no number bounds
  them but `web::limits::connections`. Under that limit a connection whose client has not
  proven its address gives way to a client over TCP: one that is closed already first, and
  else the oldest handshake, whose client is told so.

On a computer without an operating system:

- **30.** The call has the board and the machine's settings in front, as `net::machine`
  has them for one core, and the program is the same. To the network the computer is one
  machine: one card, one lease, one address. `platform::multicore<Board>` makes a board
  for all cores out of one for a single core. One core alone costs what it did before.
- **31.** Core 0 has the card and all that is about the address: DHCP, the check that
  nobody else has it, the look at the cable. The others take what it tells. Each core has
  a TCP/IP stack of its own, and frames go between the cores as copies in rings of fixed
  size; a full one loses frames, as a cable does, and counts them. Before each frame of
  its own core 0 sends one for each other core. The card's places for frames to send are
  divided by the number of cores: the others together never have the last core's part, and
  core 0 has no more than one part while others wait. Whose place comes free follows from
  the order in which the card got the frames, a bit for each, and the card says how many
  it still has. The alternative was turns at a full card, by flags and pauses: it starved
  core 0 twice and the others once, since each side's chance hung on when the other came
  back. A card that is done with its frames in another order makes the division wrong for
  a moment, never the sum. `stack::retry_output` stays: the stack's own pause doubles
  after each retry that does not send all, which a busy connection never does, so core 0
  tells its stack when half of its frames have left, or after a millisecond. Without that
  a connection beside three cores that keep a card of 16 places full sends 2,070 frames in
  a second of the simulation, and 2,583 with it. The end waits for what the others have
  sent, within the time that a network has to leave.
- **32.** `net::steer` names the core for a frame by a keyed hash, or by the port for what
  a core opened itself. A core that does not know the frame passes it on, and the last one
  answers for the machine. So there is no table of connections that a stranger could fill,
  and a listener need not be on every core.
- **33.** A UDP port has one socket on the whole machine, whose core is noted, or one on
  each core (item 39). The parts of a datagram that is too long for a frame all go to the
  one socket, by the port in the first part. The alternative, every part to every core,
  joined a stranger's fragments on each.
- **34.** A failure crosses cores as its kind, code, domain and a bounded text, and is
  thrown anew: an exception cannot leave its core there.

HTTP/3 on every core of Linux and Windows:

- **35.** Each core has a socket of its own at the one UDP port, and an endpoint of its
  own behind it (`bind_beside`). The system chooses the socket by a hash of both addresses
  and ports: Linux among sockets with `SO_REUSEPORT`, Windows by processor, so that there
  a core has the sockets of several processors. No datagram goes from core to core. On
  Windows this assumes a card whose receive scaling keeps a flow at its processor and
  counts UDP ports in its hash. No real card has been tried: a flow that moves loses its
  connection, and without the ports all clients of one address are one core's.
- **36.** The hash divides anew when a socket comes or goes. So no core answers before all
  have theirs, for a second at most, and what came earlier is dropped, for its sender
  would hear two servers. At the end each core keeps its socket until the last one has
  answered. A core that comes late or ends alone costs others some clients, and the README
  says so.
- **37.** `web::limits::connections` counts all cores and versions together, at the moment
  when a client has proven its address: of two that take the last place on two cores at
  once one is refused after its handshake, before a request of it runs. Handshakes that
  proved nothing are counted by each core alone, 256 before it asks for a proof; those
  beyond the limit give way to the next client with a proof.
- **38.** A client whose address or port changes usually comes to a core that does not
  know it, and connects again. The server says beforehand that a client is not to move
  (`disable_active_migration`), and does not hear one that did, on the same core either:
  what happens does not depend on the hash. The alternative, to pass such datagrams to the
  core that has the connection, is written on the branch `http3-cores` with a ring for
  each pair of cores, and waits for the numbers of the first benchmark. Until then such a
  client waits for its own time limit: the other core's reset carries a token that it does
  not know, for each endpoint has a key of its own.

HTTP/3 on every core of a computer without an operating system:

- **39.** As items 35 to 38, with `net::steer` (item 32) in the place of the system's
  hash. Each core that opens such a socket gets a larger ring to core 0, for its answers;
  a program without one has none of it. While a core has no socket at the port, the next
  core that has one gets its clients, and nobody else's move. Parts of a datagram to such
  a port are lost and counted: QUIC forbids them (RFC 9000 14), and joined on one core
  they would let a stranger choose it. A port from 49152 on is refused at the start, for
  `net::steer` reads a core out of such a number, and one core would have all clients.

What of decision 0029 is amended, for hosted programs that run this way:

- **13.** Item 1: the threads are not bound to processors. Tokio and .NET do not bind
  theirs, and binding gained nothing on up to 4 processors (Evidence, last item). Nor did
  it lose anything, not even beside another program that kept one of the four busy. There
  the three others were full as well, so that a thread could not move to a free one. What
  binding costs when a processor is free is not measured. So the threads stay as the
  system places them, for want of a gain that would pay for the choice of a processor.
- **14.** Item 9: one core of the program for each processor that the process may use,
  hardware threads included, and no more than its share of time. This is an assumption,
  which the quiet run compares with one for each physical core.
- **15.** Item 10: one accepting thread in place of a listener with `SO_REUSEPORT` for
  each core.

## Consequences

- A program of `net::run` pays nothing: neither it nor `system_network` changes.
- A connection that finds its core asleep costs a wake-up, and the program has one thread
  more, idle but when somebody connects.
- The accepting thread used 6.4 to 7.1 µs for each connection that was opened and reset at
  once. So one such thread would end at some 150,000 a second: an estimate, not measured.
- What stays unequal is work: a core whose few clients ask for much is busier than the
  others, and nothing moves it.
- **Open, for a quiet run with more processors** (12r's batch 7). Nothing here is measured
  on 16 or 32 real cores. (1) How evenly do connections come out there? (2) One core of
  the program for each processor, or for each physical core (item 14)? (3) How many new
  connections a second does one accepting thread take?
- **Open:** a signal between cores, for a server's event streams: an item of batch 7.
- An object given as const goes to handlers that take it as const, in `web`'s router too.
- On several cores without an operating system answers over UDP can be lost inside the
  machine, when a crowd's do not fit into the rings to core 0. Their size, 1,024 frames
  for each core, was counted with 2,000 clients on QEMU's Intel card, and is no promise
  for more. Nobody who sends over UDP hears of a loss: an item of phase 16.
- For HTTP/3 the measure of the Context is not met in one case: a client whose address
  changes notices, since it has to connect again (item 38).
- UDP doesn't say that a client is gone. So the server asks each quiet client that has a
  request open, three times a minute by default, and ends the connection of one that has
  not answered for a minute.
- **Open for HTTP/3:** a new client that waits behind a core that computes, while other
  cores sleep. Over TCP one thread deals connections out, which ends that. Over UDP the
  system's hash chooses the core, and to give the client to another costs a copy for each
  of its packets. The counts of each core, beside the benchmark's rows, are to decide it.
- `times::sending` begins again with each piece of an answer, in each version, so a client
  that takes a byte now and then keeps its answer in memory. A lowest rate is an item of
  phase 16.
- An idle connection of HTTP/2 holds about 110 KiB, most of it 100 places for streams. For
  tens of thousands of connections the places have to come with the streams: an item of
  `http2`.
- On Windows an `AcceptEx` on each core's port was turned down: it takes the next client
  whether its core is free or computes, and nobody else can have that client then. More
  than 64 processors, which Windows puts into groups, are counted by its documents' words:
  no machine here has them.
- Without an operating system (items 30 to 34) a connection is not dealt to the core that
  has the fewest, and one waits while its core computes. A program that computes on core 0
  stops everybody's frames; a queue of the card for each core would end that, and is not
  built.

## Evidence

- `libraries/net/network`: the dealing beside a plain model, in every schedule of a few
  steps, and between threads under ThreadSanitizer.
- `libraries/net/network-testing`: whole programs on a made-up machine, with a core that
  stands still, starts late, throws or leaves.
- `hal/linux/net-linux`: real threads on 4 cores. The rule for cores that were woken in
  item 8 comes from there: at a load of 11, 5 of 12 runs gave 64 connections unequally
  (44, 4, 3 and 13 in the worst), and 1 of 16 with it.
- `hal/windows/net-windows`: the same on Windows, on 4 of its processors.
- `libraries/net/web-server`: whole servers on made-up cores, and with real threads. For
  items 22 to 26 `web_server_h2_test`, `web_server_h2c_test`, `web_server_h2_bounds_test`,
  `web_server_h2_memory_test` and `web_server_cores_test`: the same pages in both
  versions, clients that go, take requests back or stop in the middle of the first bytes
  or of a head, no memory, and the end. In `http2`, `http2_refused_frame_test` refuses
  the frames of a connection one after another.
- `libraries/net/net-config`, for items 30 to 34: `net_every_core_test` on simulated cores
  that take turns, the contract of a network on each; `net_crew_threads_test` with real
  threads, under ThreadSanitizer too. In QEMU on four processors `every_core_qemu` and
  `ferry_qemu` (`examples/every-core`), the second with `web::serve` over HTTP and HTTPS.
  `hal/hyperv-board`: `hyperv_board_cores_test` on the simulated host. On a
  real Hyper-V, 2026-12-29, the ferry answered on each of 4 and of 8 processors.
- For items 27 to 29 `web_server_h3_test`, `web_server_h3_memory_test` and, over the
  sockets of Linux and Windows, `web_server_h3_system_test`; in `http3`
  `http3_for_one_test`. The benchmark's shop passes both parts of
  `benchmarks/suite/conformance.py` over HTTP/3 on Linux, asked by curl.
- For items 35 to 38 `web_server_h3_cores_test` on made-up cores, and the benchmark's
  shop, which passes both parts of `conformance.py` over HTTP/3 on three processors of
  Linux and of Windows.
- For item 39 `net_every_core_test` and `web_server_machine_h3_test` on made-up cores. The
  benchmark's shop as an image passes both parts of `conformance.py` over HTTP/3 on four
  processors in QEMU, where each core had some of ten clients that came one by one.
- Two fresh readers, one of the design and one of the hand-over, whose findings changed
  both.
- A quiet run on 2026-12-29 on up to 4 processors of the same computer, each a physical
  core of its own (`web-server`'s README has the table and how it was made). For item 13,
  the requests a second of a page that computes for some 40 µs, on four processors,
  unbound and bound (the median of three runs of 5 s): 91,211 and 91,158; beside another
  program that keeps one of the four busy, 78,831 and 78,974. The latency of the slowest
  hundredth was the same too: 0.81 and 0.79 ms, and 4.78 ms for both.
