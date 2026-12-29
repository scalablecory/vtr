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

The tool, the database, memcached and the server share half of this PC's 16 cores.

- **"Every core of the machine."** The server gets some cores and uses all of those. The
  page says how many. Scaling is shown as 1, 2 and 4 cores of one PC.
- **How fast a server is,** when the database or the tool was the limit. Such a row says
  so and is no comparison. It will happen: each call but one asks the database. So the
  server gets few cores, the others many, and `GET /me` needs memcached alone.
- **What a network does.** Loopback has no wire, no loss and no adapter.
- **Windows against Linux, or either against Hyper-V.** WSL is a virtual machine: its
  processors move over the real ones, and nothing in it can pin them. For Windows and
  Hyper-V the database is across a virtual switch. Rows are compared within one system.
- **"The fastest."** Three servers, one application, one PC, one day.

## What a run may take of the computer

The suite holds to this by itself, whatever its options say. A processor is one of the
32 that Windows counts, two for each core.

| | Processors, all programs together | Memory | Time |
|---|---|---|---|
| without options, and while developing | 4: server 2, tool 1, database and memcached 1 | 4 GiB | a few seconds a row |
| a test in ctest | 2 | 1 GiB | under a minute |
| `--full`, for a page | 16, half of the machine | 8 GiB | an end that is told before it starts |
| `--processors N` above half | N | as `--full` | the same |

- **All programs** are the server, the tool, PostgreSQL, memcached, the VM and a
  profiler, on both sides of the border between Windows and WSL. A placement that comes to
  more is refused before anything starts. One run at a time, by the measurement lock.
- **Uncapped** is uncapped on the server's processors, never on the computer's. "Every
  core" stays: vtr uses each core that it is given.
- **Above half** needs the option with its number. An agent uses it only after the owner
  has said yes to that run.
- **In WSL** all of it runs in one systemd unit of the user, which bounds processor time,
  memory without swap, and time, and needs no root. Tried on 2026-12-28 with small values:
  the limits were set, and a child that had left its session ended with the unit.
- **On Windows** a job object does the same: affinity, memory, and an end of everything in
  it when its owner is gone. There a set is made of whole cores, so that others stay free.
- **Priority** is low too: `nice` in WSL, below normal on Windows. In WSL it helps only
  against other programs in WSL. To Windows, WSL is one virtual machine, whose processors
  it moves over all cores; there the number is what protects the desktop, not `nice` and
  not the choice of processors.
- **What no limit holds:** the kernel's work for the network between Windows, WSL and the
  VM. So in rows that cross that border the tool on Windows looks at the whole computer
  each second, and ends the run when it is over 75 % busy for 5 seconds.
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

Half of the processors is less than half of the comfort: Windows spreads 16 busy ones over
all 16 cores. Whether the desktop stays smooth is not known until the owner has used it
beside a `--full` run; the numbers above are lowered if it does not.

## How a run is placed on this PC

- Linux rows: all in WSL, by `taskset`: the server on some processors, the tool on others,
  the database and memcached on more, half of the 32 at most. The sets are on the page.
- Windows rows: the server and the tool on Windows, by their processes' affinity; the
  database and memcached in WSL, since memcached has no Windows version of its own. Both
  sides count towards the half.
- Hyper-V rows: the image in the VM, whose processors count too, the tool on Windows. The
  VM has to reach the database; Windows does not route between the VM and WSL, so a way in
  is made then, which needs the owner (below).
- The servers take turns, one short run each, round after round, so that a slow drift of
  the machine meets all of them alike. It goes through `tools/perf/lock.py`, as every
  measurement does.

## What the first page looks like

**Every number here is invented.** It shows the form alone.

```text
The shop, contract 1, `browse`            2027-01-05, AMD Ryzen 9 5950X, WSL2, load 0.3
HTTP/1.1 + TLS, 128 connections, 1 request at once, 5 runs of 10 s each, by turns
16 of 32 processors, 8 GiB, low priority: server 4 (0-3, 2 cores), tool 4 (4-7),
PostgreSQL 16.16 and memcached 8 (8-15)

UNCAPPED                requests/s   (runs)        P50      P90      P99      max   server  limit
  vtr 022127b96             51,000   (50-52k)     2.2 ms   3.8 ms   8.0 ms   21 ms    99 %   server
  Tokio, axum 0.8.9         50,000   (49-51k)     2.3 ms   3.9 ms   8.1 ms   19 ms    99 %   server
  ASP.NET Core 10.0.16      49,000   (48-51k)     2.4 ms   4.1 ms   8.6 ms   33 ms    98 %   server
  vtr, Tokio and ASP.NET Core: not told apart

AT 50 % OF THE CPU         rate    measured       P50      P90      P99      max
  vtr                    25,000     50.4 %       0.4 ms   0.6 ms   1.2 ms    9 ms
  ...
AT ONE RATE, 23,000/s      ...

wrong answers 0, errors 0, late by the tool's own fault 0.0 %
PostgreSQL 61 %, memcached 12 %, tool 38 % busy
This is one PC. It says nothing of a network, or of more than 2 cores.
```

## Batches

Each ends with something to run. Sizes are lines of code with their tests, guessed from
finished parts of the same kind (`web-client` has 2,700 and 4,300 for its tests, `iocp`
2,100 and 2,600, `hyperv` 12,000 and 10,600). For time there is one measure:
`web-server`'s first batch, 4,600 lines with tests, took four hours from its plan to its
merge, half of it for readers, repairs and gates.

| | Batch | Size | Needs | Beside |
|---|---|---|---|---|
| 1 | the load tool | 5,000 | nothing | 2, 3 |
| 2 | contract, database, ASP.NET Core, then Tokio | 2,500 | the installs | 1, 3 |
| 3 | the clients of PostgreSQL and memcached | 9,000 | a PostgreSQL for the real peer | 1, 2 |
| 4 | vtr's shop on one core, the first page | 1,500 | 1, 2, 3 | 6 |
| 5 | every core on Linux and Windows | 2,500 | 4 | 6 |
| 6 | profiles in one command | 800 | 1 | 4, 5 |
| 7 | HTTP/2 and HTTP/3 for `web::serve` | 3,500 | 5 (the same files) | 8 |
| 8 | Hyper-V, on every core | 5,000 | 5 | 7 |

ASP.NET Core comes first of the servers: its clients are proven, so what fails then is the
contract. Tokio's is a second look at the same. Only then do vtr's own clients meet it.

### 1. The load tool

In benchmarks/suite/load: a program in C++ over `net::network`, one thread and one network
for each core. For the owner: point it at any server and read the table.

- [ ] Before any load: the limits of "What a run may take of the computer" (0285 item 12),
      in WSL and on Windows. Each has a test that fails without it, itself on 2
      processors:
  - [ ] a program that starts 32 busy threads, and one that changes its own affinity, get
        no more processor time than their share; one that takes memory without end is
        ended, and nothing swaps;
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
        batches and cannot start a request at a set moment. By TLS, and in clear.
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
- [ ] Each of the two read once by somebody who has not written it, with the question
      "would an expert of this platform write it so, and what did we leave slow?"

### 3. The two clients

- [ ] libraries/net/postgres (0285 item 7): the protocol without I/O first, its parser
      fuzzed, then `database`. Target of its guide:

      ```cpp
      struct product { std::int64_t id; std::string_view name; int price_cents; };

      postgres::database shop(net, "shop@127.0.0.1/shop", {.password = word, .connections = 32});
      auto found = co_await shop.one<product>("select id, name, price_cents from products "
                                              "where id = $1", id); // empty: no such row
      ```
  - [ ] A real PostgreSQL as its peer: each type, each kind of failure, a server that
        stops in the middle, a password that is wrong, more requests than connections.
  - [ ] PBKDF2 with HMAC-SHA-256 in `crypto`, which SCRAM needs.
- [ ] libraries/net/memcached (0285 item 8), likewise, with a real memcached.

### 4. The shop on vtr, on one core

- [ ] benchmarks/suite/servers/vtr, one source for Linux and Windows over HTTP/1.1,
      plain and with TLS, passes the conformance test. Its twin runs in ctest with a
      database and a cache that are made up.
- [ ] One command measures the three servers and makes the page above.
- [ ] What `web` lacks for it goes to the Linux lead as questions; what `web-server` lacks
      is built.

### 5. Every core on Linux and Windows

- [ ] The function beside `net::run`, and what is below it in the table above.
- [ ] The page has 1, 2 and 4 cores for each server (8 only in a run above half, which the
      owner has allowed), and how evenly vtr's cores were busy: `SO_REUSEPORT` divides
      connections by a hash, not in equal parts.

### 6. A profile in one command

- [ ] `suite trace vtr --rate 50% --with uprof`: starts everything, brings the load to its
      rate, collects for ten seconds, and leaves the profile and the result side by side.
      `uprof.py` and `vtune.py` run a program that ends by itself, on one processor: both
      learn to watch one that serves, on several.
  - [ ] Windows: uProf's functions, and its counters. Linux: VTune on the Linux lead's
        machine; `perf` in WSL if it can be had (it is not installed, and its counters
        there are not tried).
  - [ ] An image without an operating system: each core's busy share and vtr's own
        counters first. Functions need something that is not there: the timer's interrupt
        noting where each core was, read over HTTP and named by `symbolize.py`. Built with
        batch 8, linked only when asked for.

### 7. HTTP/2 and HTTP/3

- [ ] `web::h2` and `web::h3` for `web::serve`, on every core, and the shop with both; the
      other two servers have both.
- [ ] The three versions on one page for each server.

### 8. Hyper-V without an operating system

- [ ] The shop as an image, on one core, against the database. It turns itself off when
      nobody asks it anything for 10 seconds.
- [ ] On every core with one channel, its core handing frames to their owners.
- [ ] Subchannels in `hal/hyperv`, a channel for each core, tried on the simulated host,
      then on the real one. Kept only if the page shows that the one channel was the
      limit.

## For the owner alone

- [ ] What may be installed on this PC. All but the Windows parts go into one folder in
      WSL, without root, and are gone when it is deleted.

  | What | Download | Where | For |
  |---|---|---|---|
  | PostgreSQL 16.16, memcached 1.6.24, `libevent` | 17.5 MB, 50 MB unpacked (Ubuntu's packages, taken apart into the folder; not tried yet) | WSL | batches 2 to 8 |
  | Rust 1.101 for Linux: compiler, cargo, standard library | 127 MB | WSL | Tokio on Linux |
  | the same version for Windows, beside the nightly that is there | not looked up | the user's `.rustup` | Tokio on Windows; the nightly 1.96 may do |
  | crates and packages of decision 0285 item 2 | not known before the first build | the folder; on Windows the user's caches | Tokio, ASP.NET Core |
  | .NET for Linux | none of its own: the Windows SDK can publish for Linux, and fetches the runtime as a package (not tried). Else the SDK, 240 MB | WSL | ASP.NET Core on Linux |
  | MsQuic 2.6.0 for Linux | 2.8 MB, from Microsoft's packages | WSL | ASP.NET Core's HTTP/3 on Linux, batch 7 |

- [ ] Whether there is a second computer for the tool and the database. Without one,
      nothing can be said about a server that has a whole machine.
- [ ] For batch 8: a way for the VM to reach the database, which opens a port of this PC
      to its virtual switch and needs a rule in the firewall; and the VM's limit of 8
      processors, which is in the installed runner.
