# web::serve on every core: scratch plan

Phase 12r batches 7 and 8, decision 0285 item 9; decision number 0289 is kept for it.
Removed in a commit before the last report. **State:** the lead has approved the design
(2026-12-28: the accepting thread; 0289 amends 0029; a pool's number is the program's).
The hand-over between the cores is built (`libraries/net/network`, `detail/dealing.hpp`,
with its model tests); a fresh reader has it. A successor resumes at "Order of the work",
and takes "The second look" for the last word where it differs from the sections before
it.

## What was measured first

Ryzen 9 5950X, 4 threads, other programs running (load 2 to 7): shapes, not speeds. The
programs are not in the tree. "Fullest" is the core with the most connections over the
mean.

**Linux, TCP: who gets a connection.**

| | 64 connections, 16 cores: fullest | 1,024, 16 | A lone connection, while one of 2 to 4 cores computes for 100 ms |
|---|---|---|---|
| a listener for each core (`SO_REUSEPORT`) | 1.75 to 2.0 | 1.25 | waits when the kernel's hash picks that core (not tried alone; of 64 connections 9 to 21 had not been taken after 50 ms) |
| one listener, every core's ring accepts on it | 1.25 to 2.25; with 4 cores one took all 64 in 2 of 5 runs | 1.06 to 1.28 | waited 92 to 96 ms (median), 60 of 60 times: the kernel tells the ring that asked first, and nobody else |
| one thread that only accepts, and counts | 1.0 (4 each) | 1.0 (64 each) | taken after 0.2 to 4 ms (3 tries) |

The accepting thread used 6.4 to 7.1 µs of processor time for each connection that was
opened and reset at once, so one such thread ends at some 150,000 a second (an estimate).
Two threads of clients opened 43,000 to 55,000 a second against it.

**Linux, UDP.** A first socket that is bound without `SO_REUSEPORT`, and gets the option
afterwards, lets our others join and refuses a second program (`EADDRINUSE`).

**Windows, TCP.** 200 of 200 sockets that `AcceptEx` had accepted, and that were attached
to no port yet, worked on another thread's port.

**Windows, UDP.** `SIO_CPU_AFFINITY` does divide loopback. It goes by a hash over the
machine's 32 processors, wherever the sender runs, and a client stays with its socket.
With sockets for processors 0 to 3 alone, the first got 464 of 512 datagrams: it has the
share of all processors without a socket. With a socket for each of the 32, dealt out to
four readers, 1,024 clients came as 256, 257, 256, 255. A second program can join such a
port (no error), so the port is first bound once without the option, and closed.

## 1. What somebody writes

Today, on one core; it stays as it is, and pays nothing:

```cpp
house home;
net::run([&](auto& net) { return web::serve<lamp_api>(net, home); });
```

On every core, with one house for all of them:

```cpp
sync::guarded<house> home;
net::run_on_every_core([](auto& net, auto& home) { return web::serve<lamp_api>(net, home); },
                       home);

lamp porch(const sync::guarded<house>& home) {
  return home.with([](const house& it) { return it.porch; });
}
```

On every core, each with clients of its own, and one table of prices for all:

```cpp
struct shop {
  shop(net::core_network& net, const settings& from)
      : db(net, from.database), cache(net, from.cache) {}
  pg::pool db;
  memcached::client cache;
};

net::run_on_every_core(
    [](auto& net, auto& mine, auto& prices) { return web::serve<shop_api>(net, mine, prices); },
    net::one_each<shop>(read_settings()), read_prices());
```

The program runs once on each core, on a thread of its own (the caller's is one of them),
with a network and a loop of its own. `one_each<shop>(...)` makes a `shop` there from the
core's network and these arguments, and keeps it until the core has ended. The call
returns when all have. "Every core" is every processor that this process may use
(`taskset`, a container's set, and its share of time rounded up);
`net::run_on_every_core(net::at_most{4}, ...)` takes fewer. On one processor it runs on
the caller's thread and starts none.

Who knows Tokio finds `Arc<Mutex<T>>` in `guarded` and `Send + Sync` in what the call
refuses. Who knows ASP.NET Core finds singletons in the arguments. New to both is
`one_each`: no lock, because no other thread comes there.

**What catches sharing without care.** The program captures nothing, so all that it uses
goes through the call, which looks at the types. `web::serve` asks the run whether each
object that it is given is one of those:

| Written | What happens |
|---|---|
| `[&](auto& net) { ... home ... }` | does not compile: what the cores use is an argument |
| `house home;` as an argument | does not compile: `sync::guarded<house>` for one that all may change, `const` for one that nobody changes, `net::one_each<house>()` for one on each core |
| a type made for threads (`std::atomic`, `guarded`, one that says `using shared_by_threads = void;`) | passes, as `T&` |
| `const prices` | passes. A `const` struct with a pointer in it passes too, which nothing can see; a raw pointer, a `shared_ptr`, a `reference_wrapper`, a `std::function` by themselves are refused |
| a stream, a token, a mutex of `sync.hpp`, another network | does not compile: it belongs to one core |
| `house home;` made in the program and given to `web::serve` | does not compile, with the same three ways out. Else a lamp that is switched on through one core would be off for who asks another |
| `guarded`, `atomic` or `const` made in the program | throws at the start, before a line says that it serves: it is not one of the call's arguments. That is also the program whose `mine` is gone when its lambda returns the task |
| `home.with(...)` that returns a reference, pointer, `string_view`, `span` or task | does not compile: it would be used without the lock. A struct that holds one passes |
| two `with`, one to look and one to change | compiles, and another core may come between; the guide shows one `with` that does both |
| `with` inside `with` of the same object | panics with a sentence |
| a global or static variable | compiles, and is a race. ThreadSanitizer finds it, nothing else |
| a nightly mail sent from the program | is sent once for each core. `if (net.core().first())`; the guide has it |

`guarded` blocks a thread for as long as another one is in `with`, which cannot wait for
anything. That is Tokio's own advice for short work.

**A number that is meant for the program is the program's:** `limits::connections`,
`limits::requests`, and by proposal the clients' pools too, or `{.most = 90}` would open
2,880 connections to PostgreSQL on 32 processors. `net.core().share_of(90)` gives each
core its part, and one at least: on more than 90 cores the sum is then over it, which a
line says. Whether cores should lend each other connections is the page's to show.

**Several ports:** one `web::serve` for each, started together in the program with the
same objects, as the benchmark's contract wants them: 1.1 in the clear, TLS, and h2c.

## 2. Who gets a connection, on Linux and on Windows

**One thread does nothing but accept,** and gives each connection to the core that has the
fewest. It sleeps otherwise. It is the same code on both systems, and so are its tests.

- **The count.** Only this thread gives, so it knows what it gave each core, promised ones
  included; each core counts, in a line of memory that only it writes, how many have
  ended. Few connections with a hundred streams each are divided exactly, thousands too.
- **A core that computes.** What a core has not taken after 1 ms is withdrawn, by one
  exchange on the connection's own word, and given to the emptiest of the cores that
  sleep. When none sleeps it stays, since all are busy. So no connection waits behind a
  handler while another core has nothing to do.
- **Bursts.** Each core has a ring for 1,024 connections. When all are full the thread
  stops accepting, and the system's queue holds the rest. Nothing is dropped.
- **Who takes part.** A core joins with its `listen` and leaves when its listener goes, by
  messages to the accepting thread. It gives a core nothing before the one and after the
  other; what is still in the ring goes to the others, or at the end of the last one is
  closed, as the system does with its own queue. A core that serves only
  `if (net.core().first())`, or whose program has ended, therefore gets nothing.
- **Who owns the rings and doorbells:** the run, until all threads have ended.
- **What it costs:** a wake-up of the core for each connection that finds it asleep, and
  one thread more, idle but when somebody connects. On one processor there is neither: the
  listener is the network's own.

**Many long connections on one core, few on another:** cannot arise by arriving. It can by
leaving, and new ones then go to the empty cores first. Open connections do not move
(decision 0029), so what stays unequal is work: a core whose few clients ask for much is
busier than the others. Tokio would move tasks there. The page of batch 7 shows how busy
each core was; if that shows it, it is a later decision.

**More than one accepting thread** would be needed past the 150,000 new connections a
second. Whether 16 and 32 threads get there is measured when the owner has allowed such a
run; a second one, by `SO_REUSEPORT` on Linux, changes nothing above the listener.

All of it sits in the listener of the core's network, whose streams tell at their end that
they have gone. Reads and writes are the system's own. So `http::serve` or an echo server
has every core too. In `iocp` it needs an accept that attaches the socket to no port; in
`uring` a stream that gives its descriptor up.

RIO stays the plan's later question; it changes a stream, not who gets it.

## 3. HTTP/3

**The measure** (0289's Context has the owner's words of 2026-12-29; this is Claude's
reading): one port, and nobody outside can tell which core answers, not even a client
whose address changes. So the hop between cores below belongs to the first version, and
does not come later.

### What `web::h3` finds in `http3` and `quic` (read on 2026-12-29 at d701e87e1, no code yet)

`web::serve<api>(net, it, web::https{}, web::h3{})`: HTTP/3 at the UDP port with the
number of the TCP port, told to a browser by `Alt-Svc` in the answers of the other two
versions. Without `web::https` it does not compile, for QUIC has TLS always.

| `web::serve` needs | `http3` has | To do, and where |
|---|---|---|
| an object for each request (`for_one`) | one handler for all requests | `http3`: the same member type as in `http2`, the object in the request's record |
| at `ending`: GOAWAY, event streams stop, others go on; at `cut`: they stop | `serve(ep, stop)`: GOAWAY, all go on until `drain_timeout`, then all are closed and stopped | `drain_timeout` is `times::last_answers`; missing is the streaming handlers' stop at once, else each end with an event stream open takes five seconds |
| `answer_refusal` for its own refusals (413, 408, 431, 503) | a bare status | `http3`: `refusal_response`, as `http2` has it |
| `limits::requests_per_connection` announced | `quic::config::max_streams_bidi`, with memory for each stream from the start | with `lean_connection_storage` a stream is a record, its ring comes when bytes do; the number that is announced is a limit nobody configured, and the guide names it |
| `limits::connections` over TCP and QUIC together | the endpoint has a span of connections, fixed at its start | places that grow: an open question to the owner of `quic`. A client over the limit is refused with CONNECTION_REFUSED (RFC 9000 5.2.2), which is what a TCP client sees over https too: closed |
| the certificate and the key of `web::https` | `quic::tls_server_session` takes the chain and the key | the same `own_identity` or `given_identity`; the chain has to fit in `handshake_memory()` |
| a UDP socket at the port, on every core | `net.bind`-like calls for one socket | `SO_REUSEPORT` below |
| the peer's address for the line on wrong passwords | `quic::connection` has it | a client may change it; the line takes the one at the request |

| Who | What each sees when a part of it is missing |
|---|---|
| the UDP port is taken and the TCP port is not | the server does not start, and the line names UDP: a browser would be sent there by `Alt-Svc` |
| UDP does not get through (a firewall) | browsers stay with HTTP/2; nothing to do |
| a server restarts without `web::h3` | `Alt-Svc` lives in browsers for `ma` seconds: short (an hour), and the guide says it |

### Who owns a connection

The core whose socket got its first Initial, for its whole life. Nothing moves a
connection. Its number is in each ID that the server gives out, so from the client's
second flight on it does not matter what the system does with a datagram.

| | Linux | Windows |
|---|---|---|
| the sockets | one for each core, `SO_REUSEPORT` | one for each processor of the machine, `SIO_CPU_AFFINITY`, dealt out to the cores: with 4 cores and 32 processors 8 each |
| who gets a new client | the kernel's hash of both addresses and ports | the system's hash of the same, over all processors, not the one on which anybody runs (measured on loopback: 1,024 clients came as 256, 257, 256, 255) |
| the same client again | the same socket, while no socket joins or leaves | the same |
| a processor without a socket | cannot be | its share goes to the first socket (measured: 464 of 512 with sockets for 4 of 32). So there is one for each |
| evenly? | as a hash is: see below | more evenly than chance, for clients of one machine whose ports follow each other (the same measurement). For others not known |
| a core that joins or leaves | the kernel divides anew: clients in their first flight may change cores | the same, for the processors of that core |

**How even is that?** Unlike TCP, no thread counts and gives a connection to the emptiest
core. It would need a hop for each packet of nearly every connection. Worked out for a
hash that is as good as chance, the fullest core over the mean (400 draws, their mean):

| Connections | 2 cores | 4 | 8 | 16 |
|---|---|---|---|---|
| 64 | 1.1 | 1.3 | 1.5 | 2.0 |
| 1,024 | 1.03 | 1.06 | 1.13 | 1.2 |
| 10,000 | 1.01 | 1.02 | 1.04 | 1.07 |

TCP on Linux measured the same: 1.75 to 2.0 and 1.25 on 16 cores. So with the benchmark's
64 connections on 16 cores half of the machine is idle when the fullest core is full, if
all clients ask equally much. On 2 cores it is a tenth.

**The hard case** is another one: a new client whose core computes waits, while others
sleep. 0289 took that away for TCP (one thread deals connections out); over HTTP/3 it
stays, and 0289 names it as open.

What others do (their sources and documents, read on 2026-12-29):

| | Who gets a new connection | The same one when its address changes |
|---|---|---|
| MsQuic (Kestrel's) | the thread of the processor on which its packet came, so the system's hash. When that thread is overloaded the client is refused; to look for another is a TODO in its source | moves to the thread that gets the packets now, with new IDs |
| nginx | the hash, with `reuseport`: a socket for each process | found only with `quic_bpf`, a filter in the kernel that reads the ID |
| quinn (Tokio) | one socket and one task that reads it for all; each connection is a task that any thread may run | stays: nothing depends on the thread |

So quinn is even and has one reader as its limit; the other two are as uneven as this.
Kestrel's handlers run on .NET's pool, which spreads their work again. We have no pool
behind it, so with few busy connections we lose more than Kestrel does.

**What a person is told:** the README says "Over HTTP/3 the system chooses the core by a
hash of the addresses. With thousands of connections that is even; with 64 on 16 cores the
fullest has about twice its share, and the others wait for work." Beside it stand the
numbers for UDP on both systems, from step 7.

**What decides about a remedy:** each core counts the connections and the requests that it
had over HTTP/3. At the end the server says the sum and the fullest core's in one line,
when it had any on more than one core: "over HTTP/3: 64 connections on 4 cores, 22 of them
on one; 130,211 requests, 44,118 of them on one". The suite reads that line and puts the
fullest core beside each row of HTTP/3. If the rows show a loss, the remedy is the hop
that is there already: a core that has more than its share, or computes, gives a first
Initial on, and the owner's number in the ID does the rest. On Linux the owner can then
open a socket that is connected to that client, and the kernel delivers without a hop, for
a descriptor.

**A client whose address or port changes**

| When | Its next packets reach | What becomes of the connection |
|---|---|---|
| the hash gives the same core (1 of 4 with 4 cores) | the owner | goes on as on one core: PATH_CHALLENGE to the new address, then the switch (`paths.cpp`) |
| the hash gives another core | that core, which reads the owner's number in the ID and copies the datagram over with the new address | the same: the owner sees the new address, challenges it and answers from its own socket, which has the same port. The client sees no difference. Each later packet from there takes the hop, an estimated few microseconds |
| it changes back | the owner, without a hop | goes on |
| it takes a new ID for the move, as 9.5 asks | as above: every ID names the owner | goes on |
| before it has had a packet from us (its ID is still its own) | a core that knows nothing | an Initial begins a second connection there and the first ends by its handshake's timeout: the client's handshake goes on with whichever answers. 9 forbids clients that; a router can do it |
| after a Retry | the core that the Retry's ID names, which alone can read the token | the token is for the old address, so it is dropped, and the client begins again: as on one core |
| the server's own address changes, or the machine has several | the client's affair (`preferred_address` is not offered) | as on one core |

### Datagrams that reach a core without their connection

**The problem.** Each core has a socket at the same port, and the system chooses the
socket by the sender's address and port. A client whose port changes (a phone that goes
from the home's network to the mobile one, a router that forgets) comes to another core
from then on, where nobody knows its connection. RFC 9000 5.2.3 names the ways out: pass
packets on by their ID, or say `disable_active_migration`. Saying it is not enough: a
router's change of the port is not the client's doing, and 9 still asks the server to cope
with it.

**The rule for a datagram from the core's own socket:**

1. The ID is in the core's own table: its connection's, as today. The ordinary case, which
   costs nothing new.
2. A short header that ends in the reset token of a client at this address: that
   connection's (`reset_by`). Before step 3, since the ID of such a packet is random and
   names another core by chance.
3. The ID is 8 bytes long and names another core, whatever kind of packet it is: the
   datagram is copied to that core with the sender's address, and its bell rung. That core
   treats it by steps 1, 2 and 4: one hop at most. If that core's ring is closed (it has
   not begun, or has left), an Initial goes on to step 4: a client that sends its first
   packet again and again under one ID would else never connect. Anything else for a
   closed ring is dropped. A ring that is full drops an Initial too.
4. Otherwise as today: an Initial begins a connection here, and so on.

**No exception for Initials,** although a client draws its own first ID, which may name
another core by chance: with 16 cores 15 of 65,536 clients, who then have their connection
there and a hop for each packet. With an exception, a stranger who has seen a client's ID
could begin a connection with it on another core. If the client later moved to that core's
socket, step 1 would give its packets to the stranger's connection.

**The name in the ID.** Two bytes of the core's number and six random ones go through a
permutation of all eight, under a secret of the run: four Feistel rounds over two halves
of 32 bits, each with SipHash of the round and the other half. Who has a core's number
gets it back the same way; an ID whose number is no core's names nobody. So:

- 5.1 forbids IDs that tell an observer that they belong together: these look random.
- A client that changes a bit of its own ID gets one that names a core by chance alone, 16
  of 65,536 with 16 cores. (A number that is only masked could be flipped to its
  neighbor's: the reader of this text found it.)
- Two bytes and not one: any number of cores, and hardly an ID names one by chance. An ID
  that a core has already is drawn again, as today.
- It costs four SipHash for each ID that is made and for each datagram that is in nobody's
  table here, and nothing for an ordinary one.

A Retry's ID names its core too, since only that one can read the token. With one core the
IDs stay random, and none of this is in the program. MsQuic has the number in two bytes
too, in the clear (its `cid.h`).

**The danger is the stateless reset** (10.3.2, 21.11). A core that does not know an ID
must not answer with that ID's token while another core has the connection: a stranger who
repeats a client's packet from another port would end it. So:

- A core sends a reset only for an ID that names itself or no core at all.
- A datagram that found no room on its way is dropped and counted, never answered.
- Each core has a static key of its own, for its Retry tokens and for resets of IDs that
  name it. So a reset sent by the wrong core through a fault has a token that the client
  does not know. The key is drawn at each start today; one that outlives the program would
  have to be one for each core's number.
- An ID that names nobody is answered with the token of one key for the whole run. With
  the key of the core where it lands, one ID sent from many ports would show which ports
  share a core.
- The number of resets in 100 ms is one budget for all cores too, for the same reason: two
  atomics, touched by nobody but who sends a reset.

**Who can come, and what is lost**

| What comes | Where it goes | What is lost |
|---|---|---|
| a new client's first flight in two datagrams (a post-quantum key alone is 1,184 bytes) | both to one core, as both systems send one address and port to one socket | nothing |
| the same while a core joins or leaves: the system then divides anew | the halves may part | time: the client sends both again, now to one core. The lone half ends by `handshake_timeout` |
| one for a core that has left | its ring is closed | nothing: its connections had ended. Dropped, counted |
| a new client whose own ID names, by chance, a core that has not begun or has left | step 3: its connection begins where it is | nothing |
| the stateless reset of a client that lost its state after it had moved | a core where nobody knows the token | the owner keeps the connection until its idle timeout. It is not copied to all cores: a stranger's short datagram would then cost each of them |
| one for a core that computes | waits in the ring, as it would in the socket | nothing until the ring is full; then the newest, counted |
| invented IDs, as many as the line carries | with 16 cores 15 of 65,536 name another core | a copy and a ring of the bell for those. Nobody can aim at a core, but for the one that his own connection is on |
| a real client that repeats its own ID from many ports | to its connection's core | the ring of that core fills, and clients who moved to other sockets lose packets; the others do not |
| a packet copied and sent on by a stranger | to its connection, by the ID | nothing new: 9.3.3 is the connection's affair |
| another version, or no QUIC at all | steps 1 to 3 are not for it | nothing |

**The way between.** Each core has one ring that all others write to: 256 datagrams of up
to 1,500 bytes, copied, 384 KiB, made with `web::h3` on more than one core and never
otherwise. Clients are told the smaller of 1,500 and the pool's buffer size
(`limit_receive`; the pools have 2,048 today): one that sends more would hang once it has
moved. A longer datagram is dropped. Nobody waits for room. The bell is the one that new
connections ring, and it is rung after the datagram is published. A writer that has a
place and is stopped by the system before it publishes holds up what came behind it, as
long as that lasts; nothing is lost by it but by a ring that fills. Each core counts what
its ring had no room for. The answer leaves by the owner's own socket, which has the same
port, so answers take no hop. Only the owner answers, and it counts the whole datagram for
the limit of three times (8.1).

**The ring empties into the driver's backlog** (`detail/backlog.hpp` on `quic-rings`,
74619c03b), which `serve` fills from its socket already. So there is one place where
datagrams wait long, and one order. Nothing goes by turns between two sources.

- *When:* before each turn, which costs a look at one atomic when the ring is empty; and
  at each look at the socket, first the socket and then the ring. What the two brought
  within one look (100 µs) may stand in another order than it came. QUIC takes any order.
- *Full:* at 8 MiB the ring is not emptied either. It fills, and the core that has a
  datagram for it drops and counts. A stranger who fills the backlog delays everybody on
  that core, those who moved there included, and nobody else.
- *Its time:* each datagram carries the time at which the first core took it from its
  socket. The backlog's head gets that field (8 bytes for each datagram that waits), since
  a due timer is to wait for datagrams that came before it. All cores read one clock of
  the system. A time that is later than the owner's own "now" counts as now.
- *Passed on once:* the head also says that it was passed, so the owner passes it no
  further.
- *No frame:* passing on, emptying and ringing are plain functions over memory that is
  there from the start. `serve` awaits what it awaits now, and the bell calls `end_wait`.
  The test that refuses every block after the start runs with datagrams that are passed.
- *It needs* a socket that hands out what waits (`io::waiting_datagram_socket`), which
  Linux has and Windows does not yet: step 7 builds it there, with the sockets.

**Sockets.** A core opens its socket when its server begins, so that no client waits at a
socket of a core that never serves. At the stop it goes on, without connections of its
own, until the last core has none: else what waits at its socket is lost, and its share
goes to others (on Windows to the first socket). `serve` ends on all cores together.

- **Linux:** `SO_REUSEPORT` on each, after one bind without it, so that a second program
  at the port is refused (measured). `uring::udp_options` gets the field; `uring` is the
  Linux lead's. A filter in the kernel that chooses the socket by the ID was turned down:
  a classic one cannot compute the keyed hash, and an extended one asks for rights that a
  program seldom has.
- **Windows:** `SIO_CPU_AFFINITY` before the bind, as MsQuic does it. The first core that
  comes binds once without it and closes, so that a program which has the port is found.
  One that comes later and uses the same call gets in, and Windows says nothing; another
  vtr server is refused before that, at the TCP port of the same number. The driver
  sees one socket, however many the core has (below).
- **Not known, on both:** how a real network card divides (loopback alone was tried).
  Nothing above rests on it but how even it is.

**What several sockets on one core cost on Windows** (32 processors and 4 cores: 8 each).
At each socket one receive waits, with a buffer of 1,500 bytes of its own. When it is
complete it is the oldest datagram there; the rest is read without waiting, and the next
receive begins. This is the design, to be measured at step 7:

| | Cost |
|---|---|
| nothing comes | nothing wakes and nothing looks: a receive that waits takes no time. 32 handles and 48 KB of buffers for the machine, and what Windows keeps for a socket |
| a datagram now and then | one wake and one call that begins the next receive, as with one socket; and a copy of the datagram out of the socket's own buffer |
| one socket has everything | the driver's looks ask only the sockets that have given something since they were last found empty: that one. The seven others cost nothing. After the last datagram one call finds nothing |
| all eight have something | each is asked in turn, 16 datagrams at a time, so that a loud one does not keep the others waiting. Each has the system's buffer for itself |
| a socket that gets its first datagram while the driver works | is seen when `serve` next waits, after at most 16 datagrams of the backlog. Until then the system holds it |

A program on all processors has one socket for each core.

### Who waits for whom, between cores

| Who | For whom | How long | Then |
|---|---|---|---|
| a core with a datagram for another | nobody | - | no room, or the other has left: dropped and counted, and the client sends again |
| a datagram in the ring | the owner's loop | until its handlers suspend, as in its socket | into the backlog, behind what came before it |
| an owner that sleeps | its bell | as for a new connection | the same order as in `dealing.hpp`: say that it sleeps, look once more, sleep |
| a core that starts | the first one's key and certificate | as with https today: hears the stop | - |
| a core that starts, no memory for its ring | nobody | - | the server throws `out_of_space`, as for its first buffers |
| the last connection of a core at the stop | `drain_timeout` (`times::last_answers`) | 5 s | closed |
| a core that has no connections any more, at the stop | the last core with one: its bell rings when the count of all reaches 0 | as the line above, and until a handler that listens to nothing has ended | it closes its socket, then its ring; what lies there is counted |

### At the end: who is still there

| Goes first | Still there | So |
|---|---|---|
| a core's endpoint | others copy into its ring | the ring is the server's (`net::together`), not the core's; it is marked closed before the endpoint goes |
| a core whose `serve` throws | its clients, and others that copy into its ring | the ring closes on that way out too, by a destructor, and the core leaves the count, so that nobody waits for it. Its clients hear nothing more: their packets reach other cores, which drop them, and they give up after their own idle timeout. The throw stops the other cores as well |
| the names' secret, the run's reset key and the budget | whoever has a ring | they lie beside the rings and live as long |
| a core's network and bell | the same | the bells are the run's, as for connections |
| the last core of the port | nobody | it frees the rings on its own thread |
| the driver's receive | the socket | as today: the operation ends before `serve` returns |
| a handler that listens to nothing | its connection is closed after `cut` | `http3::serve` waits for it, and the line "still waiting" says so, as over TCP |

### What changes in which component

What `net::run` alone gives stays the same to the byte: each piece is chosen by a type.

| Component | What | Whose |
|---|---|---|
| `quic` | `core_names`: puts a core's number into an ID and reads it out; plain functions and a key. The config of an endpoint may have one: then IDs and Retry IDs are made with it, `outcome` has `other_core`, and no reset goes out for such an ID. It has the run's reset key and budget, and is asked whether a core's ring is open. A second `receive` for a datagram that was passed on, which passes nothing on | mine, all of `quic`, once `quic-rings` is merged (the lead) |
| `quic` | places that grow: when no slot is free, the endpoint asks for one more (`endpoint_config::more`, null today) and takes the connection in with a new number. One that has been free for a while goes back | the same |
| `quic` | `driver::serve` with a side entrance: it empties the ring into its backlog; who rings ends its wait. The backlog's head gets the time and "passed on". A template parameter whose default is nothing | the same, `adapter.hpp` |
| `network` | `detail/passing.hpp`: the ring, many writers and one reader, its closed mark; the bell and the look before sleep in `on_core`; `bind_for_all(at)` on a core's network | mine |
| `uring`, `net-linux` | `udp_options::reuse_port`, and the socket behind `bind_for_all` | mine; `uring` is ours while the Linux lead is away (the lead) |
| `iocp`, `net-windows` | the option; the several sockets as one, with `receive_waiting` | mine |
| `network-testing` | the made-up network divides one port by a hash that the test chooses, and can move a client | mine |
| `http3` | an object for each request; the streaming handlers' stop at once; `refusal_response`; what HTTP/2's readers found, looked for here (half a head, a reset with a handler that goes on, an answer that nobody takes) | mine |
| `web-server` | `web/h3.hpp`, an option beside `web::https`; `Alt-Svc` in the answers over TCP; one count of connections; each core's counts and the line at the end | mine |

**`limits::connections` over TCP and QUIC.** TCP's count is the accepting thread's, QUIC's
is each core's. With the limit set and `web::h3` there, each side first writes its own new
number and then reads the other's. So the sum is never over the limit; for the last place
a client on each side can be refused where one would have fitted. The counts are atomics
that exist only then.

**The user's program,** the first thing that is compiled:

```cpp
net::run_on_every_core(
    [](auto& net, auto& home) {
      return web::serve<lamp_api>(net, home, web::https{}, web::h2{}, web::h3{});
    },
    home);
```

"serving on https://127.0.0.1:8443/, on 8 cores" stays the one line. A browser comes over
HTTP/2 first and goes to HTTP/3 when it has read `Alt-Svc`. It does so only with a
certificate that it trusts. So the guide's first example says beside it that a browser may
stay with HTTP/2 under the server's own certificate, and how to see HTTP/3 all the same,
with a curl that is built for it (tried before it is written down):

```sh
curl --http3-only --insecure https://127.0.0.1:8443/porch       # the server's own one
curl --http3-only --cacert authority.pem https://lamp.example/  # one from an authority
```

`--insecure` believes any certificate, so it is for one's own machine alone.

**Order, each a commit with its tests:**

1. `core_names` and the endpoint's rule, with the model below. No sockets, no threads.
2. The ring, with its model of memory order, as `dealing.hpp` has one.
3. The driver's side entrance, on the made-up network: a client that moves, on 4 cores in
   one thread.
4. `http3`: an object for each request, the stop, the refusals.
5. Places that grow, and 10,000 quiet connections with what each holds. Until then a core
   has a fixed number of places that nobody configured, so HTTP/3 is neither called done
   nor measured with many connections before this.
6. `web::h3` on one core, both systems.
7. The sockets for each core, Linux and then Windows; `web::h3` on every core, with the
   counts of each. A fresh reader before the documents.

**Tests, each red without its line:** the rule as a plain function over what is known
here, the kind of packet, the token and the name; a model with random clients whose ports
change, on made-up cores, beside one endpoint that has them all, in which no live
connection ends by a reset and every stream arrives whole; a stranger's copy of a live
packet on each core; a stranger's Initial with a client's ID on the core to which that
client moves next; a full ring; a core that leaves while datagrams are on their way; first
flights in two datagrams while cores join; real sockets under ThreadSanitizer, with a
client that closes its socket and goes on from another port.

What the reader's findings add, by step:

- *1:* an ID with each of its 64 bits changed names a core as seldom as a random one (over
  many IDs, on 2 and 256 cores), and each number from 0 to 65,535 comes back. One ID that
  names nobody, sent to each core: the same token from all, and the budget is over for all
  at once. An ID that names a core gets that core's token wherever it lands. An Initial
  that names a core with a closed ring connects where it is, also when it is sent twice
  and when that core begins in between; with a full ring it is dropped, and connects when
  it comes again. A client that moved and lost its state: the owner ends at the idle
  timeout, and no datagram is copied twice.
- *2:* in the model a writer stops between its place and its publishing, while others
  write and the reader sleeps and wakes: nothing is lost, nothing read twice, and the
  reader is awake after the last publishing.
- *3:* a datagram of exactly the announced size arrives after a move, with pools of 2,048
  and of 1,400 bytes; one that is a byte longer is dropped and counted. A thousand clients
  that have moved say goodbye at once, and no connection stays until its timeout; the
  drops of each core are counted.
- *7:* a core whose `serve` throws; a core without connections while another drains for
  five seconds, whose clients' packets come to the first one's socket.

**Open, for the quiet run and after it**

- What a hop costs. An estimate: a copy of 1,200 bytes and sometimes a wake, a few
  microseconds.
- A client that has moved takes the hop for the rest of its connection. On Linux its owner
  could open a socket connected to it, to which the kernel delivers.
- A new connection on a core that is far fuller, or computes, could be given to another,
  for a hop with each packet: worth it for four connections with a hundred streams, not
  for thousands. The line at the end and the suite's rows decide it.

## HTTP/2 and h2c (read on 2026-12-29, no code yet)

**What somebody writes.** `web::h2{}` in the call. With `web::https` a client chooses in
the handshake (ALPN `h2`, then `http/1.1`); without it a client that begins with HTTP/2's
own first 24 bytes gets it (h2c, which browsers do not speak and proxies and load tools
do). Who does not write it links nothing of it, and its program stays the same to the
byte.

**What the server takes for granted today: one request at a time on a connection.** Each
of these is wrong with sixty at once:

| Today | With HTTP/2 |
|---|---|
| `visit` is the connection and its request (`asked`, `counted_`, `streams_`) | two things: the connection, and one for each request |
| `watched_handler`, `counted_handler`, `guarded_handler` are made once for a connection and keep the request's state | one stack of them for each request, made when it starts: the handlers stay as they are |
| `response_written()` ends *the* request | `response_written(id)`, which `http2` has |
| An event stream at the server's end is cut by cutting the connection (`visit::hard`) | only its own stream may be cut: others still get their answers |
| `awaited_read` closes a connection without a request at the end | `http2` does it: GOAWAY, a last look, the close |
| `web::limits` says "a connection has one request at a time" | the sentence goes; `requests` counts them all, whatever connection they are on |

A request for whose stack there is no memory is answered 503, as `http2` does for a frame.

**The end needs two signals in `http2`, which has one.** `run(stop)` asks every handler to
stop in the moment in which it sends GOAWAY. `web::serve` promises an open request five
seconds (`times::last_answers`) first. So `run(ending, cut)`: at `ending` GOAWAY, no new
stream, and the streaming handlers stop; at `cut` the others too. `run(stop)` stays as it
is, to the byte: what the second signal costs is only in the other call.

| Who, on an open connection | at `ending` | at `cut` |
|---|---|---|
| no request | GOAWAY, the PING's answer or `linger`, the close | is gone already |
| a request still arriving, buffered or pulled | goes on arriving, its handler is called | its handler starts with its stop requested |
| an awaited handler that runs | goes on, its answer is sent | its stop is requested; what it answers is sent |
| a streaming handler | its stop is requested: what it writes from then on fails, and its stream is reset, as with one signal | has ended, unless it does not listen |
| an answer that is on its way | goes on | goes on: `write_timeout`, `read_timeout` and `window_timeout` bound it, nothing else |
| a request on its way here | REFUSED_STREAM until the last GOAWAY; after that the client knows it by the last number | the same |
| a handler that listens to nothing | holds `run` | holds `run` |

- The fifth line: `cut` does not end the connection. A client that opens its window a
  little at a time could hold it for ever. HTTP/1.1's token for a connection
  (`visit::hard`) ends reads and writes, and `web-server`'s stream does the same here.
- "Streaming" holds a finite download too, if a streaming handler writes it. In
  `web-server` only event streams are of that kind, and there HTTP/1.1 does the same.
- `ending` is seen between two writes of the loop, not at once: a handler that always has
  something to write may not keep the loop from looking.

GOAWAY goes in two steps (RFC 9113 6.8), which `connection::shutdown` does already: first
with the highest number there is and a PING, so that no request on its way is lost without
a word; after the PING's answer with the last stream that came. A request that comes
between the two is refused by itself (REFUSED_STREAM), which tells the client that it may
ask again elsewhere. A test holds both: the last number, and that every stream up to it
was answered or refused by name.

**No limit that nobody configured** (the owner). What `http2` has now, and what becomes of
it:

| Number | What it is | Proposal |
|---|---|---|
| 100 streams for a connection (`connection_storage`) | a limit, and memory: 107,936 bytes for each connection with 100 places | places come with the streams; the setting is not sent unless configured (RFC 9113 6.5.2: then there is no limit). No memory: that stream is refused |
| 16 KiB for a field block, 16 KiB for the decoded list, 100 fields | memory of each idle connection | held only while a request's fields are read; the bound is `limits::header_bytes` |
| 4 bodies at a time (`max_request_buffers`) | a limit | none; no buffer means refused, as now |
| windows, 4 buffers of a body that a handler pulls | flow control: the client waits, nothing is refused | stays |
| 200 resets, 1,000 control frames, 4 PINGs owed | what a hostile client may do | stays, and the README names them |

The first two rows are `http2`'s own storage: the worker for many connections builds them.
The other rows are built here, and do not wait for them: the number of places is a
template argument until then.

**What one client can cost that opens streams as fast as it can.** Read from the code and
added up, not measured:

- *What it pays:* a request whose fields are all in HPACK's tables is about 14 bytes.
- *What we hold for it:* a page of 4 KiB for its head, a buffer of 4 KiB for its answer,
  and about 700 bytes for its place: some 9 KiB, and the handler's own frame. With a body
  also `receive_bytes` (16 KiB) and at most `body_bytes` (64 KiB), but for those the
  client sends the bytes. So 1.6 MB from one client can hold 1 GB here.
- *To bring down later, not in this batch:* the 4 KiB for the answer are not needed before
  the handler writes, and an awaited handler holds them while it waits. The early 503
  stays (the lead): a handler that has done something and then cannot answer is worse. A
  buffer taken at the first write is possible only where it can be shown that the handler
  has nothing to undo by then.
- *Why HTTP/1.1 did not have this:* there each waiting request costs the client a
  connection and us a descriptor, of which there are only so many.

| How it keeps them open | What ends each | What bounds their number |
|---|---|---|
| it opens no window, so no answer can go | `times::sending`, 30 s | nothing |
| it opens its window by a byte every 29 s (HTTP/1.1: reads so slowly) | nothing: the 30 s begin again with each piece that goes (phase 16, item 14) | nothing |
| it sends a head slowly | `times::head`, 10 s, and with it the whole connection | one for a connection |
| it never ends the body | `times::head` and `times::body`, 40 s | nothing |
| the program's handler is slow, or an event stream | the handler alone | nothing |
| it reads nothing at all | the server stops reading while it cannot write, and closes after 30 s | what fits in between |
| it opens and resets | the stream at once, its handler when it sees its stop | 200 (`reset_budget`), one earned back for each answer; the handlers that still run count to the limit on requests |

So no bound of the protocol stops it: the times end what is old, and not how much comes in
30 seconds. Without a configured limit it goes on until there is no memory. Then the next
request is refused, which may be another client's; and a system that promises more memory
than it has (Linux does by default) can end the program before that.

What a person can configure, and what a client over it sees:

| `web::limits` | Counts | Over it |
|---|---|---|
| `connections` (there) | all of the server | 503 and closed; over https closed |
| `requests` (there) | all of the server | 503 |
| `requests_per_connection` (new, `no_limit`) | one HTTP/2 connection | announced to the client (SETTINGS_MAX_CONCURRENT_STREAMS), so an honest one waits and nothing fails; who ignores it is refused, REFUSED_STREAM, before memory is taken |

`requests` alone does not keep one client from taking all places from the others; the new
one does, together with `connections`, and gives a sum that a person can work out: 1,000
connections with 100 requests each are at most 900 MB before bodies and handlers. HTTP/1.1
has one for each connection in any case. The lead has accepted it (2026-12-29). The guide
will say beside `web::from_everywhere`, with an example, that without it one client can
use all memory, since a server for strangers is the one that needs it; no warning at the
start. A request over `requests` is refused before it gets its page and its buffer.

**h2c's first bytes.** With `web::h2` and without https, up to 24 bytes are read before it
is known who serves; then the chosen server gets them first.

| The client sends | It gets |
|---|---|
| the 24 bytes, also one at a time | HTTP/2 |
| `POST`, `PUT`, `PATCH`: like it for one letter | HTTP/1.1 at the first byte that differs, nothing lost |
| a part of them, then nothing | closed after `times::head`, as a head that does not end |
| nothing | closed after `times::silence` |
| a part of them at the server's end | closed: no request has come |
| `Upgrade: h2c` | HTTP/1.1; RFC 9113 3.1 took the upgrade away |

**Tests, each red without its line:** sixty requests on one connection with the limit at
ten; a wrong password on one stream beside a right one; an event stream and a slow page on
one connection at Ctrl-C, where the page still comes; a reset stream gives its place back
more often than there are places; 1,000 idle connections and what each holds; both first
tables; the same pages through both versions compared; on 1, 3 and 4 cores.

**Order:** the two signals in `http2`; a request's own state in `web-server`, with
HTTP/1.1 still the only version and the sizes compared; `web::h2` over https; h2c; the
shop.

## 4. The rest of the server

- **Stop.** The run hears Ctrl-C once, for all cores, and keeps it: a core that asks late
  still learns of it. `net.core().end_all()` is the program's own stop, from any core.
  When a program throws, the others are stopped in the same way, and the call throws what
  came first. A program that does not listen to the stop holds the end up, and after five
  seconds a line names its core.
- **Limits are the server's, not a core's, and exact.** `limits::connections` is compared
  with the accepting thread's own sum. `limits::requests` needs one counter for all cores,
  touched only by who sets that limit: two atomic operations a request, to be measured.
- **Lines** come once: "serving on http://127.0.0.1:8080/porch, on 16 cores"; at the end
  one sum of what is still open; a failed handler or a wrong password one a second for the
  program.
- **Counters** stay each core's. `net.core()` tells how many connections it has had.
- **https:** one key and certificate for all, made or read by the first core while the
  others wait, and constant afterwards; each core has its random numbers. The password and
  its cookie likewise. There are no tickets today; their keys would lie there too, as
  QUIC's secret does.
- **`web::found_as`:** the first core alone has the name on the network, and its lines.
  Sixteen of them would take each other for other computers.
- **HTTP/2:** `web::h2{}` beside `web::https{}` offers it in TLS. Without, the port is in
  the clear and speaks both: a connection that begins with HTTP/2's preface is HTTP/2
  ("prior knowledge"; RFC 9113 dropped the upgrade), any other HTTP/1.1. So the contract's
  h2c port is a `web::serve` with `web::port` and `web::h2{}`.

What the cores of one server share is one block of the run. The n-th `web::serve` of each
core belongs to the n-th of the others, also with port 0, and the block stays until the
run ends.

### How `web::serve` is built for it

New code runs only under `if constexpr` where the network has `core()`. No class that is
there gets a template parameter (names go into the images' tables). What is new and no
template is in a source file of its own, `src/many_cores.cpp`.

- **What the cores have together** is a `net::together<T>` at the listener's port: the
  first server that comes makes it, the last that leaves ends it. A port that all have
  left and that is opened anew has a new one.
- **"serving on ..., on 3 cores"** is told by the last core that is ready, or a second
  after the first with the number that is ready then. "Port 80 is in use" is told by the
  core that tried it (`core().failed_elsewhere()`).
- **At the end** the sums are told by the last that arrives at each stage. A core that
  leaves or throws has arrived with 0. "Ctrl-C again ends at once" only after a key
  (`core().stopped_by_key()`).
- **Descriptors run out:** the accepting thread gives the failure to one core. "Quiet for
  an hour" is the server's, and the number that is open is that of all
  (`listener.open_at_failure()`).
- **Limits:** `connections` by `listener.most(n)`; `requests` by one atomic, there only
  when the limit is set. Who has not said the password takes no place.
- **Key, certificate, password:** whoever comes first makes or reads them; the others look
  each millisecond, and hear the stop. A failure is thrown on every core. Afterwards they
  are constant; each core has its own random numbers.
- **Name:** the first that joins has it on the network. The others copy the page for a
  foreign name out of what they have together.
- **What the program made itself:** before the first line, each object that the routes
  lead to and that is not `const` has to lie in an argument of the call
  (`core().is_argument()`). If not, `invalid_argument`, with a text that names `guarded`
  and `one_each`. A type cannot tell a `house home;` in the program from `one_each`'s, so
  this is seen at the start and not by the compiler.
- **Each core's own:** the date line, arenas, counters, the limits on refusals.

## 5. What one core pays

Nothing: `net::run` and `system_network` do not change. `run_on_every_core` gives the
program a `net::on_core<system_network>`, a type of its own, and `web::serve` asks for
`net.core()` at compile time. Shown by the machine code and size of `hello_web`,
`porch_lamp` and `clipboard_uefi`, equal to the byte before and after.

## 6. Hyper-V, and tests

An image has no listener to share: there each core has its own stack, and frames are led
to their owner as in `multiqueue-http`, so connections are divided by a hash, not by
counting. The cores are started by the system's part (`net-linux`, `net-windows`, a
board), and nothing portable names a thread; `guarded` needs a spin lock there. The
programs above stay as they are. It is batch 10, after these.

The twin: the same `on_core`, rings and counts over the made-up network, all cores driven
in one thread, with seeds: bursts of 64 and 10,000, a core that stands still, full rings,
a core that joins late, leaves early or throws, a stop while a connection is on its way. A
plain model beside it says who must have how many. On Linux and Windows the real threads,
on 4 cores, also under ThreadSanitizer: every core answers, 64 connections are divided 16,
16, 16, 16, and a lone connection does not wait for a core that computes.

## Order of the work

1. `sync::guarded`; `net::run_on_every_core` and `on_core` in `network`, with the twin.
2. Linux below it; `web::serve` on it, HTTP/1.1 and HTTPS. Hand-over 1.
3. Windows. Hand-over 2.
4. HTTP/2 and h2c, on one core and on all. Hand-over 3.
5. HTTP/3, after the many-connections worker's QUIC. Hand-over 4.

Decision 0289 amends 0029: item 1 (pinned threads: Tokio and .NET do not pin, so it is
measured at the first build), item 9 (one executor for each physical core: here one for
each processor, as Tokio and .NET count) and item 10 (`SO_REUSEPORT` for each core).

## Windows, before its code

**State (2026-12-29):** Linux is merged (051d37d54). This is next, then HTTP/2, HTTP/3.

**Who takes connections:** one thread, as on Linux, with the same `doors` and `dealing`. An
accept on each core's port was turned down: an `AcceptEx` that waits takes the next client
whether its core is free or computes, and that client waits there. The keeper's listener
belongs to no port. It takes a plain `accept` that never waits, and sleeps on one event:
`FD_ACCEPT` of each door sets it, and so does a ring. No operation is in flight at the
door, so its close needs to wait for none. `AcceptEx` from the keeper stays possible if the
accepts of one thread turn out to be the limit; it is measured.

**What a full core does:** nothing new. The keeper keeps one connection in hand and accepts
no more; up to 65,535 wait in the system's queue. Beyond that Windows refuses, and its
clients try again for two seconds.

**How a core is woken:** its `bell` is an event and a count that live as long as the run, for
others ring it before the core has its port and after that is gone. `iocp::doorbell` ties
its own event to a port; it gets a form that takes one from outside.

| Who | ... rings or accepts while | ... goes first |
|---|---|---|
| a core's port | the bell counts, and the next wait finds it | the tie is taken back on that core's thread, when `hear` ends or is destroyed; the event stays |
| the keeper | a core closes a port: only a mark; the keeper closes | it ends after all cores, and closes the doors that are left |
| an accepted socket | it belongs to no port; whoever holds `passed` closes it | the core cannot attach it: a stream that is closed already, whose first read says so |
| Winsock itself | each port holds it with a count | the last port goes before the doors: a door holds a count of its own |

**What an accepted socket takes over from its listener** and may not: that it does not wait,
and the event. Both are taken off, and tests ask for them, for `TCP_NODELAY`, and that no
child process gets the handle.

**How all end:** as on Linux. The console's handler rings each call of `ctrl_c`, whichever
thread it is on.

**How many cores:** the processors of the process's mask, which a job's is in; fewer where
the program has a default CPU set, or a job holds it to a share of time (hard cap). Beyond
64, Windows deals processors out in groups. A program that nobody restricts takes those of
all groups on Windows 11 and Server 2022, which spread its threads over them, and those of
its own group before. Not tried: no machine here has more than 32.

**Nothing in it changes what the program sees**, but for what `usable_cores` counts.

## The second look, by the same reader

What it found in the approved text, and what is built instead. "Done" is in `dealing.hpp`.

| Finding | Now |
|---|---|
| 1. The flag for the bell does not say that a loop sleeps | done: a word of its own, which `on_core` writes around its wait |
| 2. Offers to a listener that does not accept yet; connections passed round for ever | a core joins at its first `accept`; done: a thing waits twice as long before each further move |
| 3. No second look for what stays, and none when all rings are full | done: the dealing thread looks each millisecond while something waits |
| 4. A core that stands still stays the favourite | done: nothing more for it until it has looked |
| 5. A word that is used again lets a connection be taken twice | done: only the core frees its cells, in their order |
| 6. A failed accept has no way to `web::serve` | the accepting thread waits a tenth of a second and tries again; one core hears of it and says the line; a failure that is no outcome ends the run with a throw |
| 7. `limits::connections` compared by the core refuses one that was within it | the accepting thread knows the limit and marks the connection as one too many; done: such a one is in no count |
| 8. Leaving by messages can fail | done: a state of the seat, and the bell |
| 9. Waiting for ever for a key that the first core never makes | whoever comes first makes it; its failure is everybody's, and the wait hears the stop. The same for the name on the network. A thread that cannot be started ends the others, and the call throws |
| 10. The n-th `web::serve` of each core may be another one behind `if (first())` | they belong together by table and port, and by their order for port 0 alone |
| 11. What is left when the last core leaves is closed without a word | counted, and in the line at the end |
| 12. The first connection of each port goes to the first core | done: the fewest over all ports |
| 13. `const prices` read by the program itself is refused | passes: each core has its own, and nobody changes it. Only what the cores share must be an argument |
| 14. `mine.db` is refused, `*mine.repo` too | a part of an argument passes (its address lies in it). What is behind a pointer does not, and the message says: pass `mine`, and take `mine.repo` in the handler |
| 15. Options go round the check | `arenas_from` is looked at like a state object; one core at a time calls the function of `tells`; `kept_in` holds the caller's place, of which each core only reads |
| 16. `one_each`'s own arguments | the same rules, and each core gets them as `const&` |
| 17. `one_each<house>()` is the easy way past the message, and the wrong one for a lamp | the message names `guarded` first, and says of `one_each` that the other cores do not see a change |
| 18. A `const` type with a `mutable` cache is a race | in the guide with the two others that nothing sees. For a raw pointer the message says `std::string` |

## What a fresh reader found in `dealing.hpp`

It found no lost or doubled connection and no missing memory order. Each finding is
repaired in the header with a case in `network_dealing_test`, or is a duty of who calls
it, which the header's top now states and `on_core` has to keep:

| Finding | Now |
|---|---|
| 1. A closed port's seats dangle in the cores' lists | duty: cores, seats and bells live until all threads have ended; what is open there still counts |
| 2. After `full`, `look` could say that nothing is due | it says so until a thing has a place |
| 3. One look moved one thing to each core that sleeps | it moves all that waited, evenly |
| 4. After two moves a thing stayed for good | it waits 1, 2, 4 ... 128 looks before the next move |
| 5. A core that stands still at one port got another port's | it is asked at all its ports |
| 6. `take` did not say whether a thing counts | it does |
| 7. Bells: how long they live, more rings than sleeps | duty: a bell takes any number; the run owns them |
| 8. Who rings the dealing thread, and the order at several ports | duty: `join`, `leave`, and `ended` under a limit ring it; the test with threads does it with two ports |
| 9. Taking all before the first handler runs | duty: take one, let it begin, take the next |

## What the first reader found, and what became of it

| Finding | Now |
|---|---|
| 1, 5. The cores handed on to each other by a rule that skews a burst, needs promises that a core's own count cannot hold, and asks the ring what it does not know | one thread gives, and counts what it gave |
| 2. A lone connection may wait for a core that computes, on one listener | measured: it does, 60 of 60. Dropped |
| 3. On Windows nobody could keep what no core takes; the socket is attached too early | the system's queue keeps it; a new accept in `iocp` |
| 4. A core that has stopped looks like the emptiest | cores join and leave; the run owns rings and bells |
| 6, 7. `guarded` made in the program, and a `mine` that is gone when serving starts, compile | `one_each`, and a check at the start; `web::per_core` is gone |
| 8. `guarded` lets views out; no signal between cores for event streams | views are refused; the signal is an open item for the plan, the shop has no use for it |
| 9, 10, 11. The name at home, port 0, a Ctrl-C that a late core misses | decided above |
| 12. `share_of(90)` throws on 128 cores | one at least, and a line |
| 13. Three points of 0029 change and one was named; 16 and 32 cores not measured | all three named; the run waits for the owner's word |
| 14. No stream tells that it has ended | `on_core` has a stream of its own |
| 15. Hyper-V is one paragraph | batch 10, named |
