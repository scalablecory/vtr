# Phase 12r: The benchmark suite (M6)

The owner's request (2026-12-28), word for word:

> # Benchmark Tool
>
> Have a background agent create a benchmarking tool. This tool will support:
>
> - Measurement: Latency.
> - Measurement: Requests Per Second.
> - Measurements: at P50, P90, P99.
>
> - Load: uncapped requests per second (to test an overloaded server. made to understand throughput scalability)
> - Load: capped requests per second (to test a server at 25% CPU usage, 50% CPU usage, 75% CPU usage. made to understand latency scalability)
> - Load: configurable concurrent connections.
> - Load: configurable concurrent requests per connection. For HTTP/1 this is like a pipeline depth, for HTTP/2 and HTTP/3 these are concurrent requests.
>
> We will need three servers with the same implementation (two in C++, the other in C#)
>
> - Platform: VTR (Windows, Linux, Hyper-V No-OS)
> - Platform: Tokio (Windows, Linux)
> - Platform: ASP.NET Core (Windows, Linux)
>
> VTR implementation should be multi-threaded to use every core on the machine, in all three.
>
> The scenario will be 5-10 REST APIs. A realistic API set. One of the APIs is to login and receive a bearer token, the other APIs use the token. The token is looked up in memcached, then in Postgres. Data is stored and retrieved from Postgres.
>
> The tool will become our primary suite to compare performance against other implementations.
> The tool will become our primary suite to collect traces from for optimization.

And later the same day, word for word:

> make sure the benchmark avoids eating up 100% system CPU while in deevelopment. i don't want the host system to lag out.

> the cap needs to be 4 threads. i have 16 cores and 32 threads. 16 threads will just take the full CPU. be smarter.

The rest of this file is Claude's reading, by an agent and the PC lead, but where the
owner is named.

- Tokio is a Rust runtime, so its server is in Rust. "Two in C++" is taken as a slip.
- The bullets are the scope. What is added is what they cannot do without: a client for
  PostgreSQL and one for memcached, a server on every core, and HTTP/2 and HTTP/3 where
  `web::serve` has none.
- The application is a small shop, eight calls:
  [`benchmarks/suite/contract.md`](../benchmarks/suite/contract.md). The choices and what
  was turned down: [decision
  0285](../design/decisions/0285-a-benchmark-suite-and-its-other-programs.md).
- Placed in M6, whose subject is speed, by the lead. The work need not wait for M5b and
  M5c: only its last items touch what they change. The alternative was a milestone of its
  own.
- Phase 12h's "TechEmpower's benchmarks" uses the PostgreSQL client and the load tool from
  here; its own items stay there.

**Reached when** one command measures the shop on vtr, Tokio and ASP.NET Core, on Windows
and on Linux, over HTTP/1.1, HTTP/2 and HTTP/3, and on vtr on Hyper-V without an operating
system, each vtr server on every core it is given; a page shows requests a second and P50,
P90 and P99, uncapped and at 25, 50 and 75 % of the CPU; and one more command gives a
profile of the same load.

## What stands on 2026-12-28

Read in the source; nothing was built or run for it. "One" is a server on one core.

| | HTTP/1.1 | HTTP/2 | HTTP/3 | Every core |
|---|---|---|---|---|
| Linux | one: `web::serve`, `web-host` | one: `web-host` | one: `web-host` | HTTP/1.1 alone, in `examples/multicore-http` on `http::serve`: one executor and one `SO_REUSEPORT` listener for each core. No framework, no TLS |
| Windows | one: `web::serve` over `iocp` | no server; the layers pass their tests over `iocp` | no server; QUIC alone serves over `iocp` | nothing |
| Hyper-V, no OS | one: `web::serve` on `hyperv-board`, and hello-web | one: hello-web | one: hello-web | nothing serves. The cores start there, each with its timer and doorbell (`hyperv_smp_demo`, four on the real host). `examples/multiqueue-http` serves on up to four cores, on virtio-net under QEMU |

So one source file serves HTTP/1.1 on all three today, on one core, by `web::serve`. The
largest gap is every core, and it is different work on each:

| Where | What is missing | Whose files | The smallest honest way |
|---|---|---|---|
| all | a call that starts a program on each core | `network`, `net-linux`, `net-windows` (the PC's) | a function beside `net::run`, each core with its own network, table and clients |
| Linux, TCP | `net-linux`'s `listen` does not pass `reuse_port` on | `net-linux` (the PC's); `uring` has it | pass it on |
| Linux, UDP | `uring::udp_options` has no `reuse_port` | `uring` (the Linux lead's) | a question under the claim: one field, as TCP has it |
| Windows, TCP | "a port belongs to one thread": an accepted socket joins its listener's port | `iocp` (the PC's) | the accepted socket is joined to the port of the core that it is handed to, in turn, over `mpsc_ring` and `iocp::doorbell` |
| Windows, UDP | no two sockets on one port | `iocp` (the PC's) | `SIO_CPU_AFFINITY`. First an experiment: whether it divides loopback traffic at all is not known. Else one core receives and hands on |
| Hyper-V | one adapter, one channel, one core; `net::machine` belongs to one core | `hyperv`, `hyperv-board`, `net-config` (the PC's) | first `multiqueue-http`'s way: the channel's core hands each frame to its owner. Then NetVSC's subchannels, one for each core, the host dividing the flows |
| Hyper-V | at most 16 cores in an image (`VTR_MAX_CORES`), 8 processors and 4 GiB in the installed runner | `cmake/`, `tools/hyperv` | the first is a number; the second needs the owner |
| all, HTTP/2 and HTTP/3 | `web::serve` has neither | `web-server` (the PC's), on `http2`, `http3`, `quic` as they are | two options, `web::h2` and `web::h3`, named as `web-host`'s |
| HTTP/3 with many connections | the QUIC endpoint finds a connection by looking through all ("fine for tens", its README) | `quic` (the Linux lead's) | a finding, with a number from this suite: connections against time |

## What is never claimed from one machine

All programs of a run share 4 of this PC's 32 threads, and the server has one of them.

A page made so can tell: how many requests one thread of each server answers; its latency
at a quarter, half and three quarters of that thread; whether a change of vtr made it
faster; and where vtr's time goes. It cannot tell:

- **How a server grows with cores,** or what "every core of the machine" gives. That is a
  run above the cap, which the owner allows each time.
- **Which platform is faster on a real server.** Tokio's work-stealing threads and .NET's
  server garbage collector are made for many threads; .NET does not even use the latter on
  one (Microsoft's guide). vtr is made of loops of one thread each. So one thread may
  flatter vtr, and the page says so above its first table.
- **How fast a server is,** when the database or the tool was the limit. Such a row says
  so and is no comparison. It can happen: each call but one asks the database. `GET /me`
  alone needs memcached alone.
- **What a network does.** Loopback has no wire, no loss and no adapter.
- **Windows against Linux, or either against Hyper-V.** WSL is a virtual machine: its
  processors move over the real ones, and nothing in it can pin them. For Windows and
  Hyper-V the database is across a virtual switch. Rows are compared within one system.
- **"The fastest."** Three servers, one application, one PC, one day.

## What a run may take of the computer

The cap is the owner's: 4 threads. The suite holds to it by itself. A thread here is one
of the 32 processors that Windows counts, two for each core.

| | Threads, all programs together | Memory | Time |
|---|---|---|---|
| every run, a page too | 4: server 1, tool 1, PostgreSQL and memcached 2 | 4 GiB | an end that is told before it starts |
| a test in ctest | 2 | 1 GiB | under a minute |
| `--processors N`, only by the owner's yes | N | 4 GiB, or as `--memory` says | as every run |

- **All programs** are the server, the tool, PostgreSQL, memcached, the VM and a
  profiler, on both sides of the border between Windows and WSL. A placement that comes to
  more is refused before anything starts. One run at a time, by the measurement lock.
- **Uncapped** is uncapped on the server's thread, never on the computer's. "Every core"
  stays: vtr uses each core that it is given.
- **More than 4** needs the option with its number. An agent uses it only after the owner
  has said yes to that very run.
- **In WSL** all of it runs in one systemd unit of the user, which bounds processor time,
  memory without swap, and time, and needs no root. Tried on 2026-12-28 with small values:
  the limits were set, and a child that had left its session ended with the unit. But a
  unit is started by systemd, not by the shell that asks for it, so it does **not**
  inherit that shell's affinity: seen the same day, a shell bound to 4 processors beside a
  systemd with all 32. So the suite reads its own affinity and gives the unit that set or
  less.
- **On Windows** a job object does the same: affinity, memory, and an end of everything in
  it when its owner is gone.
- **Priority** is low too: `nice` in WSL, below normal on Windows. In WSL it helps only
  against other programs in WSL. To Windows, WSL is one virtual machine, whose processors
  it moves over all cores; there the number is what protects the desktop, not `nice` and
  not the choice of processors.
- **What no limit holds:** the kernel's work for the network between Windows, WSL and the
  VM. So in rows that cross that border the tool on Windows looks at the whole computer
  each second, and ends the run when it is over 50 % busy for 5 seconds.
- **Memory** is reckoned before the start: connections, PostgreSQL's processes and its
  cache, and 19 MiB for each login at once. A run that cannot fit, or a computer with too
  little free, is refused. A server that reaches the limit is reported as that, not as
  slow.
- **A stop:** Ctrl+C, a crash or `kill -9` of the tool, or a lost terminal ends all that
  it started, the databases too. The Windows side ends itself when it has not heard from
  the WSL side for 5 seconds. A VM is different: the installed runner takes no stop and
  turns it off when its time is over. So the image turns itself off when nobody has asked
  it anything for 10 seconds.
- **Builds** of the servers use 2 jobs at low priority.

## How a run is placed on this PC

- Linux rows: all in WSL, by `taskset`: the server on one thread, the tool on one, the
  database and memcached on two. Nothing shares the server's core where the affinity that
  the suite was started with leaves room for that; the page names the threads either way.
- Windows rows: the server and the tool on Windows, by their processes' affinity; the
  database and memcached in WSL, since memcached has no Windows version of its own. Both
  sides count towards the 4.
- Hyper-V rows: the image in a VM of one processor, the tool on Windows on one. The
  VM has to reach the database; Windows does not route between the VM and WSL, so a way in
  is made then, which needs the owner (below).
- The servers take turns, one short run each, round after round, so that a slow drift of
  the machine meets all of them alike. It goes through `tools/perf/lock.py`, as every
  measurement does.

## What the first page looks like

**Every number here is invented.** It shows the form alone.

```text
The shop, contract 1, `browse`            2027-01-05, AMD Ryzen 9 5950X, WSL2, load 0.3
HTTP/1.1, 128 connections, 1 request at once, 5 runs of 10 s each, by turns
4 threads of 32, 4 GiB, low priority: server 1, tool 1, PostgreSQL 16.16 and memcached 2
One thread each: this says nothing of how a server grows, and may flatter vtr.

UNCAPPED, TLS           requests/s   (runs)        P50      P90      P99      max   server  limit
  vtr 022127b96             13,000   (12-14k)     9.1 ms    14 ms    22 ms   41 ms    99 %   server
  Tokio, axum 0.8.9         13,000   (12-14k)     9.2 ms    14 ms    21 ms   39 ms    99 %   server
  ASP.NET Core 10.0.16      12,500   (12-13k)     9.6 ms    15 ms    25 ms   60 ms    98 %   server
  not told apart
UNCAPPED, PLAIN HTTP       ...

AT 50 % OF THE CPU         rate    measured       P50      P90      P99      max
  vtr                     6,500     50.4 %       0.4 ms   0.6 ms   1.2 ms    9 ms
  ...
AT ONE RATE, 6,200/s       ...

TO THE DATABASE         connections   sent behind another   waited for a connection
  vtr                             8                  61 %                       2 %
  Tokio                          16                  48 %                       2 %
  ASP.NET Core                   64             cannot                       18 %

sessions not in memcached 5.0 %, looked up in PostgreSQL (asked for: 5 %)
wrong answers 0, errors 0, late by the tool's own fault 0.0 %
PostgreSQL 61 %, memcached 12 %, tool 58 % busy
This is one PC. It says nothing of a network.
```

## How each server reaches its databases

Found by the intent check: a client that sends statements behind others on one connection
needs few connections; one that lends a connection to a request makes the others wait. A
small number for all would have let vtr win by that alone. So:

- **PostgreSQL.** Tokio's `tokio-postgres` sends statements behind each other by itself
  when a client is shared: its server shares some for single statements and lends others
  (`deadpool-postgres`) for transactions. `Npgsql` 11 has removed its multiplexing mode,
  since it "did not scale well with high concurrency", so ASP.NET Core lends, by its own
  makers' choice. vtr does as Tokio.
- **The number of connections** is each server's own, up to 100, `Npgsql`'s default. Short
  runs with 8, 16, 32, 64 and 100 find what suits each, and the page shows it.
- **memcached.** Neither `memcache-async` nor `EnyimMemcachedCore` is known to share a
  connection between requests, so each may have as many as there are requests at once, up
  to 1,024. `EnyimMemcachedCore` gives up after 100 ms without a free one, which would
  look like a miss: its pool is made as large as the load.
- **The page** shows for each server the connections in use, the statements sent behind
  another, and the requests that waited for a connection.

## Batches

Each ends with something to run. Sizes are lines of code with their tests, guessed from
finished parts of the same kind (`web-client` has 2,700 and 4,300 for its tests, `iocp`
2,100 and 2,600, `hyperv` 12,000 and 10,600). For time there is one measure:
`web-server`'s first batch, 4,600 lines with tests, took four hours from its plan to its
merge, half of it for readers, repairs and gates.

| | Batch | Size | Needs | Beside |
|---|---|---|---|---|
| 1 | the load tool | 5,000 | nothing | 2, 3 |
| 2 | contract, database, ASP.NET Core and Tokio, their page | 2,500 | the installs; 1 for the page | 3 |
| 3 | the two clients, as far as the shop needs them | 6,000 | the installs, for real peers | 1, 2 |
| 4 | vtr's shop on one core, the page of all three | 1,500 | 1, 2, 3 | 6 |
| 5 | Hyper-V on one core | 1,000 | 4, the owner's way in | 6, 7 |
| 6 | profiles in one command | 800 | 1 | 4, 5 |
| 7 | every core on Linux and Windows | 2,500 | 4 | 5, 9 |
| 8 | HTTP/2 and HTTP/3 for `web::serve` | 3,500 | 7 (the same files) | 9, 10 |
| 9 | the rest of the two clients | 3,000 | 3 | 7, 8 |
| 10 | Hyper-V on every core | 4,000 | 5, 7 | 8, 9 |

ASP.NET Core comes first of the servers: its clients are proven, so what fails then is the
contract. Tokio's is a second look at the same. Their page tries the tool, the contract
and the search for a share of the CPU before vtr's clients rest on them.

### 1. The load tool

In benchmarks/suite/load: a program in C++ over `net::network`, one thread and one network
for each core. For the owner: point it at any server and read the table.

- [ ] Before any load: the limits of "What a run may take of the computer" (0285 item 12),
      in WSL and on Windows. Each has a test that fails without it, itself on 2
      processors:
  - [ ] a program that starts 32 busy threads, and one that changes its own affinity, get
        no more processor time than their share; one that takes memory without end is
        ended, and nothing swaps;
  - [ ] started from a shell that is bound to some processors, nothing runs on others;
  - [ ] a placement above the budget is refused, also when only both sides of the border
        together are above it, and so is a second run beside the first;
  - [ ] after Ctrl+C, `kill -9` of the tool, a closed terminal, and the end of the time,
        no program that it started is left on either side.
- [ ] Closed loop and open loop (decision 0285 item 3), `--connections`, `--at-once`,
      `--rate`, `--seconds`, `--warm-up`, `--runs`; P50, P90, P99 and the maximum from a
      histogram of its own whose error is under 1 %; the largest and least of the runs.
  - [ ] HTTP/1.1 with pipelining. An order is never sent behind another request, nor
        another behind it (RFC 9112 9.3.2); the page says so when `--at-once` is over 1.
  - [ ] HTTP/2 over `http2::connection` in the client's role: `http2::client` sends in
        batches and cannot start a request at a set moment. By TLS alone.
  - [ ] HTTP/3 over `quic::connection` with `http3`'s frames and `qpack`; the tree has a
        client for tests alone (`vtr/http3/testing/client.hpp`).
- [ ] Every answer's status and length is checked, and of one in a hundred all of it.
      Wrong answers, errors and refusals are counted apart, and are no requests done.
- [ ] `--server-cpu 50` finds the rate (0285 item 4). A share that cannot be reached is
      said, with what stopped it.
- [ ] It says when it is the limit itself (0285 item 6).
- [ ] Its judges: `wrk` within the spread of both; a server in C with a set delay, whose
      percentiles are known; a simulated network with exact ones, a server that stands
      still for a second among them, which a closed loop hides and an open one must show.
- [ ] A result as a file, and `compare` for two of them.

### 2. The contract, the database and the first two servers

- [ ] The database: schema and data from `contract.md`, a fresh copy for each run, both
      programs started and stopped by the suite, on loopback alone.
- [ ] The conformance test: every call and every failure of the contract against a running
      server, bodies compared byte for byte but for tokens, ids and times; a token from
      one server is good at another; memcached stopped in the middle. The contract is then
      frozen as version 1.
- [ ] The server on ASP.NET Core, for Windows and Linux.
- [ ] The server on Tokio, for Windows and Linux.
- [ ] Each of the two read once by somebody who has not written it, with the questions
      "would an expert of this platform write it so, what did we leave slow, and what did
      we make special?"
- [ ] The number of connections of each found ("How each server reaches its databases"),
      and the three counts of it on the page.
- [ ] The page of these two, on Linux and on Windows, by TLS and in plain HTTP, with 5 %
      of sessions that memcached does not have, and the share that it measured.
- [ ] The second mix, `browse-login`, with a login in every 1,000 requests: what a
      password hash of 20 ms does to the answers beside it.

### 3. The two clients, as far as the shop needs them

- [ ] libraries/net/postgres (0285 item 7): the protocol without I/O first, its parser
      fuzzed, then `database` with single statements, transactions, the pool, and the
      types of the contract. Target of its guide:

      ```cpp
      struct product { std::int64_t id; std::string_view name; int price_cents; };

      postgres::database shop(net, "shop@127.0.0.1/shop", {.password = word, .connections = 32});
      auto found = co_await shop.one<product>("select id, name, price_cents from products "
                                              "where id = $1", id); // empty: no such row
      ```
  - [ ] A real PostgreSQL as its peer: each of those types, each kind of failure, a server
        that stops in the middle, a wrong password, more requests than connections, and a
        request whose client has gone away while its statement runs.
  - [ ] PBKDF2 with HMAC-SHA-256 in `crypto`, which SCRAM needs.
- [ ] libraries/net/memcached (0285 item 8) with `get`, `set` and `delete`, likewise, with
      a real memcached.

### 4. The shop on vtr, on one core

- [ ] benchmarks/suite/servers/vtr, one source for Linux and Windows over HTTP/1.1,
      plain and with TLS, passes the conformance test. Its twin runs in ctest with a
      database and a cache that are made up.
- [ ] One command measures the three servers and makes the page above.
- [ ] vtr's server read by somebody who has not written it, with the same questions as the
      other two: what was left slow, and what was made special for this test?
- [ ] What `web` lacks for it goes to the Linux lead as questions; what `web-server` lacks
      is built.

### 5. Hyper-V without an operating system, on one core

- [ ] The shop as an image, against the database, beside the two other platforms' numbers
      of Windows. It turns itself off when nobody asks it anything for 10 seconds.

### 6. A profile in one command

- [ ] `suite trace vtr --rate 50% --with uprof`: starts everything, brings the load to its
      rate, collects for ten seconds, and leaves the profile and the result side by side.
      `uprof.py` and `vtune.py` run a program that ends by itself, on one processor: both
      learn to watch one that serves, on several.
  - [ ] Windows: uProf's functions, and its counters. Linux: VTune on the Linux lead's
        machine; `perf` in WSL if it can be had (it is not installed, and its counters
        there are not tried).
  - [ ] An image without an operating system: each core's busy share and vtr's own
        counters.

### 7. Every core on Linux and Windows

- [ ] The function beside `net::run`, and what is below it in the table above.
- [ ] Shown to work within the cap: the server on 2 threads, the tool and the databases on
      1 each, `GET /me` alone, and how evenly vtr's threads were busy (`SO_REUSEPORT`
      divides connections by a hash, not in equal parts).
- [ ] A page of 1, 2, 4 and 8 threads for each server: a run above the cap, when the owner
      has said yes to it.

### 8. HTTP/2 and HTTP/3

- [ ] `web::h2` and `web::h3` for `web::serve`, on every core, and the shop with both; the
      other two servers have both.
- [ ] The three versions on one page for each server.

### 9. The rest of the two clients

- [ ] What decision 0285 items 7 and 8 name and the shop does not use: a statement
      cancelled at the server, the other types; their guides, examples and benchmarks.

### 10. Hyper-V on every core

- [ ] On every core with one channel, its core handing frames to their owners.
- [ ] Subchannels in `hal/hyperv`, a channel for each core, tried on the simulated host,
      then on the real one. Begun only if a page shows that the one channel was the limit.

### Later, by itself

- [ ] The functions in which an image spends its time: the timer's interrupt notes where
      each core was, read over HTTP and named by `symbolize.py`; linked only when asked
      for. When a profile of an image is wanted that Windows and Linux cannot give.

## For the owner alone

- [ ] What may be installed on this PC. All but the Windows parts go into one folder in
      WSL, without root, and are gone when it is deleted.

  | What | Download | Where | For |
  |---|---|---|---|
  | PostgreSQL 16.16, memcached 1.6.24, `libevent` | 17.5 MB, 50 MB unpacked (Ubuntu's packages, taken apart into the folder; not tried yet) | WSL | from batch 2 on |
  | Rust 1.101 for Linux: compiler, cargo, standard library | 127 MB | WSL | Tokio on Linux |
  | the same version for Windows, beside the nightly that is there | not looked up | the user's `.rustup` | Tokio on Windows; the nightly 1.96 may do |
  | crates and packages of decision 0285 item 2 | not known before the first build | the folder; on Windows the user's caches | Tokio, ASP.NET Core |
  | .NET for Linux | none of its own: the Windows SDK can publish for Linux, and fetches the runtime as a package (not tried). Else the SDK, 240 MB | WSL | ASP.NET Core on Linux |
  | MsQuic 2.6.0 for Linux | 2.8 MB, from Microsoft's packages | WSL | ASP.NET Core's HTTP/3 on Linux, batch 8 |

- [ ] Whether there is a second computer for the tool and the database. Without one,
      nothing can be said about a server that has a whole machine.
- [ ] For batch 5: a way for the VM to reach the database, which opens a port of this PC
      to its virtual switch and needs a rule in the firewall.
- [ ] After batch 7: whether, and when, a run above 4 threads may be made to show how the
      servers grow; for the VM the installed runner allows 8 processors at most.
