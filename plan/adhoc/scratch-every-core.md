# web::serve on every core: scratch plan

Phase 12r batches 7 and 8, decision 0285 item 9; decision number 0289 is kept for it.
Removed in a commit before the last report. **State:** the design is written and waits for
a verdict; nothing is built. A successor resumes at "Order of the work".

## What was measured first

Ryzen 9 5950X, 4 threads, other programs running: shapes, not speeds. The programs are not
in the tree.

**Linux, TCP: who gets a connection.** "Fullest" is the core with the most connections
over the mean.

| | 16 connections, 16 cores | 64, 16 | 1,024, 16 | one of 4 cores computes for 100 ms: taken after 50 ms, of 64 |
|---|---|---|---|---|
| a listener for each core (`SO_REUSEPORT`) | 3.0 to 4.0 | 1.75 to 2.0 | 1.25 | 43 to 55: the others wait in its queue |
| one listener, every core's ring accepts on it | 1.0 to 2.0 | 1.25 to 2.25 | 1.06 to 1.28 | all 64, but in two of five runs one core took them all |

Connections opened a second did not differ within the noise, with 2 and 4 cores. More
cores were not tried. When one of the listeners of a group closes, those that wait in its
queue get a reset (8 of 20 here).

**Linux, UDP.** A first socket that is bound without `SO_REUSEPORT`, and gets the option
afterwards, lets our others join and refuses a second program (`EADDRINUSE`).

**Windows, TCP.** 200 of 200 sockets that `AcceptEx` had accepted for one completion port
worked on another thread's port.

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
  pg::pool db;
  memcached::client cache;
};

task<void> sell(net::core_network& net, const settings& from, const prices& list) {
  shop mine{pg::pool(net, from.database), memcached::client(net, from.cache)};
  co_await web::serve<shop_api>(net, web::per_core(mine), list, web::https{}, web::h2{});
}

int main() {
  net::run_on_every_core(sell, read_settings(), read_prices());
}
```

The program runs once on each core, on a thread of its own (the caller's is one of them),
with a network and a loop of its own. The call returns when all have ended. "Every core"
is every processor that this process may use (`taskset`, a container's set, and its share
of time rounded up); `net::run_on_every_core(net::at_most{4}, sell, ...)` takes fewer. On
one processor it runs on the caller's thread and starts none.

Who knows Tokio finds `Arc<Mutex<T>>` in `guarded` and `Send + Sync` in what the call
refuses. Who knows ASP.NET Core finds singletons in the arguments, and in `per_core`
something new: no lock, because no other thread comes there.

**What catches sharing without care.** What comes in from outside the program goes through
the call's arguments, and those are looked at by type:

| Written | What happens |
|---|---|
| `[&](auto& net) { ... home ... }` | does not compile: the program captures nothing; what all cores use is an argument |
| `house home;` as an argument | does not compile: a `house` that all cores may change needs `sync::guarded<house>`, or is given `const`, or is made in the program, one for each core |
| a type made for threads (`std::atomic`, `guarded`, one that says `using shared_by_threads = void;`) | passes, as `T&` |
| `const prices` | passes, as `const T&`. A `const` struct with a pointer in it passes too: nothing can see that (a raw pointer, a `shared_ptr`, a `reference_wrapper`, a `std::function` by themselves are refused) |
| a stream, a token, a mutex of `sync.hpp`, another network | does not compile: it belongs to one core |
| `house home;` made in the program and given to `web::serve` | does not compile without `web::per_core(home)`. Else a lamp that is switched on through one core would be off for who asks another, and nothing would say so |
| `home.with(...)` that returns a reference, or a task | does not compile: it would be used without the lock |
| `with` inside `with` of the same object | panics with a sentence |
| a global or static variable | compiles, and is a race. ThreadSanitizer finds it, nothing else |
| a nightly mail sent from the program | is sent once for each core. `if (net.core().first())`; the guide has it |

`guarded` blocks a thread for as long as another one is in `with`, which cannot wait for
anything. That is Tokio's own advice for short work.

A number that is meant for the program is the program's: `limits::connections`,
`limits::requests`, and by proposal the clients' pools too, or `{.most = 90}` would open
2,880 connections to PostgreSQL on 32 processors. `net.core().share_of(90)` gives each
core its part (the first ones one more). With fewer than one for each core it throws,
naming both numbers.

## 2. Linux, and who gets a connection

**One listener, every core accepts on it,** not one for each core as the plan's table had
it: then no connection waits behind a core that computes, a second program is refused as
today without a trick, and a listener that closes resets nobody.

What the measurement lacks is balance, so the cores count. Each has its number of open
connections in a line of memory that only it writes. Who accepts looks at the others: when
it has more than the one with the fewest, by over an eighth of that number, it hands the
connection on. So few connections, each with a hundred streams, are divided exactly, and
thousands to an eighth. A core that has not yet taken what was handed to it gets no second
one, so at most one waits behind a handler that computes. With nobody to hand it to, or a
full ring, the core keeps it: nothing is waited for or dropped.

**Many long connections on one core, few on another:** cannot arise by arriving. It can by
leaving, and new ones then go to the empty cores first. Open connections do not move
(decision 0029), so what stays unequal is work: a core whose few clients ask for much is
busier than the others. Tokio would move tasks there. The page of batch 7 shows how busy
each core was; if that shows it, it is a later decision.

Handing over: the descriptor goes through a `sync::mpsc_ring` of the other core, whose
doorbell rings if it sleeps (one message for each such connection, never for a request).
This sits in the network's listener: `accept()` gives a stream, taken by this core or
handed to it. So `web::serve`, `http::serve` or an echo server need nothing for it.

## 3. Windows

**TCP:** one thread does nothing but accept, on a port of its own, and hands each
connection to the core that has the fewest, by the same ring and count. It sleeps
otherwise. The plan's table had one of the cores do it: while a handler computes there,
nobody at all would get in. Every connection costs one wake-up of another thread (5 µs for
a round, `iocp`'s README).

**UDP, for HTTP/3:** a socket for each processor of the machine, dealt out to the cores.
Outside loopback the adapter's own hash decides, which is not tried here.

RIO stays the plan's later question; it changes a stream, not who gets it.

## 4. HTTP/3

As the many-connections worker proposes, agreed: byte 0 of our 8-byte ID is the core's
number XOR a byte of SipHash over the other seven under a secret of all cores; own table
first, on a miss one hop at most; a new client stays where it arrives. An invented ID
rarely costs a hop: with 16 cores, 240 of 256 values name no core.

What it gets from here: `net.core().index()` and `.count()` (at most 256), the secret, and
the ring: 256 datagrams of up to 1,500 bytes for each core, copied in with
`try_push_with`, 384 KiB, only with `web::h3`. A full ring drops and counts.

On Linux `uring::udp_options` gets `reuse_port`, set after the bind of the first socket.

Two questions for its time, not for now:
- A new connection on a core that is far fuller than another could be given to that one,
  and each of its packets then pays the hop. With 4 connections of 100 streams it is
  worth it, with thousands not. To be measured.
- On Linux the core that owns a connection could open a socket connected to that client:
  the kernel then delivers there, and the hop ends, for a client that moved too.

## 5. The rest of the server

- **Stop.** Ctrl-C is heard by every core's `web::serve` (`ctrl_c` serves several threads
  today), and each ends as it does now. `net.core().end_all()` is the program's own stop,
  from any core. When a program throws, the others are stopped in the same way, and the
  call throws what came first. A program that does not listen to the stop holds the end
  up, and after five seconds a line names its core.
- **Limits are the server's, not a core's.** `limits::connections` and `limits::requests`
  are exact: one counter each for all cores, touched only by who sets the limit. For
  `requests` that is two atomic operations a request on one line of memory, to be
  measured; without a limit there is none.
- **Lines** come once: "serving on http://127.0.0.1:8080/porch, on 16 cores"; at the end
  one sum of what is still open; a failed handler one a second for the program.
- **Counters** stay each core's. `net.core()` tells how many connections it has and how
  many were handed on.
- **https:** one key and certificate for all, made or read by the first core while the
  others wait, and constant afterwards; each core has its random numbers. The password
  likewise. There are no tickets today; their keys would lie there too. So does QUIC's
  secret.
- **HTTP/2:** `web::h2{}` beside `web::https{}` offers it in TLS; without, it is h2c: a
  connection that begins with HTTP/2's preface is one ("prior knowledge"; RFC 9113 dropped
  the upgrade). HTTP/1.1 goes on at the same port.

What the cores of one server share is one block, which the first `web::serve` on the port
makes and the last one destroys.

## 6. What one core pays

Nothing: `net::run` and `system_network` do not change. `run_on_every_core` gives the
program a `net::on_core<system_network>`, a type of its own, and `web::serve` asks for
`net.core()` at compile time. Shown by the machine code and size of `hello_web`,
`porch_lamp` and `clipboard_uefi`, equal to the byte before and after.

## 7. Hyper-V, and tests

`on_core` asks its network for a doorbell and a listener that may be shared. An image's
has none to share: there each core has its own stack, and frames are led to their owner as
in `multiqueue-http`, so connections are divided by a hash, not by counting. Threads are
started by the system's part (`net-linux`, `net-windows`, a board), and nothing portable
names one; `guarded` needs a spin lock there. The programs above stay as they are.

The twin: the same `on_core`, rings and counts over the made-up network, all cores driven
in one thread, with seeds; a core that stands still; a full ring; a stop while a
connection is being handed over. Beside it on Linux and Windows the real threads, on 4
cores, also under ThreadSanitizer: every core answers, and 64 connections are divided 16,
16, 16, 16.

## Order of the work

1. `sync::guarded`; `net::run_on_every_core` and `on_core` in `network`, with the twin.
2. Linux below it; `web::serve` on it, HTTP/1.1 and HTTPS. Hand-over 1.
3. Windows. Hand-over 2.
4. HTTP/2 and h2c, on one core and on all. Hand-over 3.
5. HTTP/3, after the many-connections worker's QUIC. Hand-over 4.

Not decided here, to be measured at the first build: whether to bind each thread to its
processor (Tokio and .NET do not).
