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

> note the 4 threads are just while you're developing it. it's not a hard limit for the tool.

The rest of this file is Claude's reading, by an agent and the PC lead, but where the
owner is named.

- Tokio is a Rust runtime, so its server is in Rust. "Two in C++" is taken as a slip.
- The bullets are the scope. What is added is what they cannot do without: a client for
  PostgreSQL and one for memcached, a server on every core, and HTTP/2 and HTTP/3 where
  `web::serve` has none.
- "H2 and H3 are needed too, as well as HTTPS." (the owner, 2026-12-28, when told that the
  load tool speaks plain HTTP/1.1 only). Claude's reading: in the tool and in all three
  servers, as a part of what makes the suite finished ("Batches", the order).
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
| HTTP/3 with many connections | `http3::server` looks through all connections in each turn; the QUIC endpoint no longer does (decision 0287) | `http3` | [phase 16](phase-16-performance-loop.md), item 1 |

## What is never claimed from one machine

The tool, the database, memcached and the server share this PC's 32 threads.

- **"Every core of the machine."** The server gets some threads and uses all of those. The
  page says how many. How servers grow is shown for 1, 2, 4, 8 and 16 threads of one PC.
- **How fast a server is,** when the database or the tool was the limit. Such a row says
  so and is no comparison. It will happen on many threads: each call but one asks the
  database. `GET /me` alone needs memcached alone.
- **Anything of a server with many threads, from a run with one.** Tokio's work-stealing
  threads and .NET's server garbage collector are made for many; .NET does not even use
  the latter on one (Microsoft's guide). vtr is made of loops of one thread each, so one
  thread may flatter it.
- **What a network does.** Loopback has no wire, no loss and no adapter.
- **Windows against Linux, or either against Hyper-V.** WSL is a virtual machine: its
  processors move over the real ones, and nothing in it can pin them. For Windows and
  Hyper-V the database is across a virtual switch. Rows are compared within one system.
- **"The fastest."** Three servers, one application, one PC, one day.

## What a run takes of the computer

A thread here is one of the 32 processors that Windows counts, two for each core.

- **The default is every thread that the suite was started with:** a quarter for the
  server, a quarter for the tool, half for PostgreSQL and memcached. Who runs it wants a
  result, and a server is measured best with as much as the others leave it. That the
  database needs the most is a guess until batch 2 has measured it. `--server`, `--tool`
  and `--database` set each number, `--memory` a limit; there is none without it.
- **Before it starts** it prints what it will use and for how long: "32 threads of 32:
  server 8, tool 8, databases 16; about 6 GB; 9 minutes".
- **It never widens** the set of threads that it was started with. It passes the set on:
  to its systemd unit, which does not inherit it (seen on 2026-12-28: a shell bound to 4
  threads beside a systemd with all 32); to Windows as a number of threads, since the two
  systems do not share affinities; to a VM as its number of processors.
- **Memory** is reckoned before the start: connections, PostgreSQL's processes and its
  cache, and 19 MiB for each login at once. When the computer has less free, the suite
  says so and does not start.
- **One run at a time,** by the measurement lock.
- **A stop leaves nothing running:** Ctrl+C, a crash or `kill -9` of the tool, or a lost
  terminal ends all that it started, the databases too. In WSL all of it is one systemd
  unit of the user, without root, whose end is the end of every program in it; on Windows
  a job object does the same, and ends itself when it has not heard from the WSL side for
  5 seconds. A VM is different: the installed runner takes no stop and turns it off when
  its time is over. So the image turns itself off when nobody has asked it anything for 10
  seconds.

## While it is developed on this PC

The owner's rule for us, not the tool's: 4 threads.

- An agent starts the suite, and all else, from a shell that is bound to 4 threads. The
  suite then divides those: server 1, tool 1, databases 2. Tests in ctest take 2.
- Its builds use 2 jobs, and it runs with `nice`.
- The page of such a run says by itself that it was bound to 4 of 32 threads and is no
  result to compare platforms by. It does show whether a change made vtr faster on one
  thread, and that the suite works.
- Claude's reading: a run by an agent on more than 4 threads of this PC waits for the
  owner's word, since it can make the desktop lag.

## How a run is placed on this PC

- Linux rows: all in WSL, by `taskset`, server, tool and databases on threads of their
  own, and on cores of their own where there are enough. When two must share, the page
  says which.
- Windows rows: the server and the tool on Windows, by their processes' affinity; the
  database and memcached in WSL, since memcached has no Windows version of its own.
  Nothing in WSL can choose a real processor, so there the numbers are kept apart but the
  threads may meet; the page says so.
- Hyper-V rows: the image in the VM, the tool on Windows. The VM has to reach the
  database; Windows does not route between the VM and WSL, so a way in is made then, which
  needs the owner (below).
- The servers take turns, one short run each, round after round, so that a slow drift of
  the machine meets all of them alike. It goes through `tools/perf/lock.py`, as every
  measurement does.

## What the first page looks like

**Every number here is invented.** It shows the form alone.

```text
The shop, contract 1, `browse`            2027-01-05, AMD Ryzen 9 5950X, WSL2, load 0.3
HTTP/1.1, 128 connections, 1 request at once, 5 runs of 10 s each, by turns
32 threads of 32: server 8, tool 8, PostgreSQL 16.16 and memcached 16

UNCAPPED, TLS           requests/s   (runs)        P50      P90      P99      max   server  limit
  vtr 022127b96            101,000   (99-103k)    1.1 ms   1.9 ms   4.0 ms   21 ms    99 %   server
  Tokio, axum 0.8.9        100,000   (97-102k)    1.2 ms   2.0 ms   4.1 ms   19 ms    99 %   server
  ASP.NET Core 10.0.16      99,000   (96-101k)    1.2 ms   2.1 ms   4.4 ms   33 ms    98 %   server
  not told apart
UNCAPPED, PLAIN HTTP       ...

AT 50 % OF THE CPU         rate    measured       P50      P90      P99      max
  vtr                    50,000     50.4 %       0.4 ms   0.6 ms   1.2 ms    9 ms
  ...
AT ONE RATE, 49,000/s      ...

SERVER THREADS                1        2        4        8       16
  vtr                    13,000   26,000   51,000  101,000  140,000 limit: database
  ...

TO THE DATABASE         connections   sent behind another   waited for a connection
  vtr                             8                  61 %                       2 %
  Tokio                          16                  48 %                       2 %
  ASP.NET Core                   64             cannot                       18 %

sessions not in memcached 5.0 %, looked up in PostgreSQL (asked for: 5 %)
wrong answers 0, errors 0, late by the tool's own fault 0.0 %
PostgreSQL 61 %, memcached 12 %, tool 58 % busy
This is one PC. It says nothing of a network.
```

The same page from a run that was bound has this as its second line:

```text
BOUND TO 4 OF 32 THREADS by who started it: no result to compare platforms by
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

**The order** (proposed on 2026-12-28, after the owner's words on HTTPS, HTTP/2 and
HTTP/3, and accepted by the lead that day): 1, 2, 3, 4, 7, 8, then 5, 6, 9 and 10. The
lead's condition: Hyper-V on every core (10) is one of the owner's three platforms by
name, so each page has its row, as "not measured", until it is. The numbers stay as they
are, since other texts name them. In batch 1 the tool learns HTTPS, HTTP/2 and HTTP/3, in
this order, before its result file, `compare` and its Windows build. In batch 2 ASP.NET
Core and Tokio have all of them from the start, where their platform does. vtr's HTTP/2
and HTTP/3 (batch 8) come before the profiles (batch 6), and with them batch 7, which
changes the same files. The alternative was profiles first: they would help to make
HTTP/1.1 faster while the suite could not yet compare what most people's browsers speak.

### 1. The load tool

In benchmarks/suite/load: a program in C++ over `net::network`, one thread and one network
for each core. For the owner: point it at any server and read the table.

- [ ] Before any load: placement and the stop ("What a run takes of the computer", 0285
      item 12), in WSL and on Windows, each with a test:
  - [ ] started from a shell that is bound to some threads, nothing runs on others, and on
        Windows on no more than as many;
  - [ ] server, tool and databases are on threads of their own, and where they cannot be
        the page says so; what will be used is printed first;
  - [ ] after Ctrl+C, `kill -9` of the tool, a closed terminal, and the end of the run, no
        program that it started is left on either side.
- [ ] Closed loop and open loop (decision 0285 item 3), `--connections`, `--at-once`,
      `--rate`, `--seconds`, `--warm-up`, `--runs`; P50, P90, P99 and the maximum from a
      histogram of its own whose error is under 1 %; the largest and least of the runs.
  - [x] HTTP/1.1 with pipelining, on Linux, for a page that is asked for with GET:
        `benchmarks/suite/load`, a program of its own that needs no suite.
  - [x] The warm-up lasts 15 s at least and goes on, to 60, until successive seconds agree
        within 5 % (or as well as they do by chance), by the same rule for all servers;
        the report says how long it took and whether the server became steady
        (`load_histogram_test`, `load_program_test`). It is one for all runs and shares,
        and no server is started again between them.
  - [ ] It on Windows: the parts are portable, and what it asks of the system is there for
        Linux alone.
  - [ ] The shop's mix of calls. An order is never sent behind another request, nor
        another behind it (RFC 9112 9.3.2); the page says so when `--at-once` is over 1.
  - [x] HTTPS for HTTP/1.1, by TLS 1.3 (`load_secure_test`, and `load_https_test` against
        OpenSSL). The server's certificate is checked: by the system's authorities, or by
        what `--trust` names, and a refusal says what to type. The report names the
        protocol, and how many handshakes fell into the measured time.
  - [ ] Each protocol against ASP.NET Core's server too, before a number counts: a tool on
        vtr's own `tls`, `http2` and `quic` can hide a fault that both of its ends share.
        The report names the protocol that was spoken, for the two below too, and never
        takes another one in silence.
    - [x] HTTP/1.1 by TLS 1.3, by hand (2026-12-28): `load` with 64 and 10,000 connections
          against Kestrel, whose TLS is OpenSSL; no request lost or wrong. Kestrel speaks
          TLS with `--listen-tls` (`benchmarks/suite/contract.md`, `conformance.py`).
    - [x] HTTP/2 by TLS 1.3, by hand (2026-12-28): a page of the shop that needs a
          session, with 1 and 10 streams on each of 64 connections, no request lost or
          wrong; and 101 streams refused, since Kestrel takes 100.
    - [x] h2c and HTTP/2 by TLS against the shop on Tokio, by hand (2026-12-28), the same
          check: no request lost or wrong.
    - [x] h2c against ASP.NET Core's server, by hand (2026-12-29): a page of the shop with
          1, 10 and 100 streams at once and with a rate, no request lost or wrong. The
          default warm-up went on for 20 s there.
    - [ ] HTTP/3.
    - [ ] A script that repeats all of it.
  - [x] HTTP/2 over `http2::connection` in the client's role: `http2::client` sends in
        batches and cannot start a request at a set moment. By TLS, and without it with
        prior knowledge (h2c); `--h3c` says that there is no such thing. `--at-once` is
        the number of streams (`load_http2_test`, `load_http2_fuzz`).
    - [x] A connection of HTTP/2 has 2^30 requests in it (its stream numbers end). After
          them the tool makes a new one (`load_http2_test`, with a limit of 50).
    - [x] At most 100 requests at once on a connection, Kestrel's own limit, for every
          server; `--at-once` over it is refused with that reason (`load_words_test`).
    - [x] After a GOAWAY new requests go to a new connection at once, and the old one ends
          its streams; one with an error is told by its name and counts as the server's
          failure; the lowest stream limit of the run is told (`load_http2_test`).
          HTTP/3 takes the same shape (`benchmarks/suite/load/link.hpp`).
    - [x] A test that sees a slow tool on a busy computer: its instructions and processor
          time for a request, for HTTP/1.1 and HTTP/2 (`load_program_test`).
    - [ ] The same for HTTP/3.
    - [ ] The tool's work for a request grows with the streams on a connection (11,000
          instructions at 100): the tool looks through the requests, and
          `http2::connection` through its slots. Harmless with the limit of 100.
  - [x] By TLS it offers `TLS_AES_128_GCM_SHA256` and X25519 alone, since .NET cannot pin
        them on the server's side everywhere; the report names them, and
        `benchmarks/suite/contract.md` has the line (`load_https_test`, `tls::over`).
    - [ ] The same for QUIC, with HTTP/3.
  - [ ] HTTP/3 over `quic::connection` with `http3`'s frames and `qpack`; the tree has a
        client for tests alone (`vtr/http3/testing/client.hpp`).
    - [ ] `tls-connect` offers publicly what a client of QUIC needs of its `tls::detail`:
          the check of a server's certificate that keeps why it said no
          (`remembering_authenticator`), and that reason thrown as `connect` throws it
          (`raise_error`).
  - [x] 10,000 connections and more over HTTP/1.1, for servers that hold tens of thousands
        (`plan/rules.md`, "Between embedded and general purpose"). Measured with 10,000,
        and with 40,000 on two addresses (`--addresses`): the times of 64, and about 4 KB
        each (`benchmarks/suite/load/README.md`, `load_program_test`). All are gone
        through before the first request is due and after the last, at no time between.
    - [x] The same with https: 10,000 connections to Kestrel at 2,000 requests a second,
          225 MB, so about 20 KB each (measured by hand, 2026-12-28).
    - [x] The same with HTTP/2: 10,000 connections to the shop on Tokio at 2,000 requests
          a second, 292 MB by TLS and 106 MB without (by hand, 2026-12-28). The tool's own
          part of the times was large (P99 4.6 ms without TLS), on a computer that other
          programs used as well.
    - [ ] The same with HTTP/3.
- [x] Every answer's status, length and content is checked against the first answer. Wrong
      answers and lost requests are counted apart, and are no requests done.
- [ ] `--server-cpu 50` finds the rate (0285 item 4). A share that cannot be reached is
      said, with what stopped it.
  - [x] For HTTP/1.1 on Linux, one share or several: the listening program is found by its
        socket, and its share is what it and its children computed over the processors
        that it was given: those that it may run on, or `--server-processors`
        (`load_share_test`, `load_server_cpu_test`).
  - [x] A share that a server does not reach by its own design is a result ("full at 24.9
        % of 4 processors"). The busiest thread's share is in every table, and a share too
        small for so many requests is refused (`--server-pid` names the right process).
  - [x] The rate is the one of the share, not the first that is near: within 1.5 % for
        shares from 25 % on, for made-up servers whose share grows with the rate's 0.4th
        to 3rd power, and with a part that never ends (`load_share_test`).
  - [x] A server that computes a fifth of its time without requests: at 25 %, with looks
        up to a point off, 19 of 20 searches end within a tenth of the true rate. It is
        looked at for longer, and the report says how much of the rate a point is
        (`load_share_test`).
  - [x] A server whose threads may run on other processors than it was started on (MsQuic
        binds its own to all of the computer) gets no share: both numbers are told, with
        `--server-processors` as the way out. Looked at again after each run, since such
        threads can come with the load (`load_share_test`, `load_server_cpu_test`). With
        MsQuic itself it is to be seen with HTTP/3.
  - [ ] No test sees that such a look takes four times as long: the search says so
        (`share_search::longer`, tested), and `rate_for` in `main.cpp` does it, untested.
  - [ ] Work in another process that is only a part of all goes unnoticed: a share is
        refused only under a microsecond for each request.
  - [ ] What the system computes for the server outside of its threads (0285 item 5; at
        most about 2 points on loopback, by a reader's measurement), and a container that
        may use less than its processors, which has to be said with `--server-processors`.
- [x] It says when it is the limit itself (0285 item 6): threads busy for over 70 % of the
      time, a delay of its own over a tenth of the times that it tells, or a wait for a
      processor that another program had.
  - [ ] That the server stood in line for a processor is told by the part of the time that
        it wanted one. For a server that computes a few microseconds for a request of
        milliseconds that part can be large, and its times hardly longer.
- [x] With a rate all threads take from one line of due requests, so a request waits only
      while no connection is free, and the number of threads changes no time.
  - [ ] A connection that is just being made again counts as a free one, so a request can
        wait for it while another connection is open and idle.
- [x] Requests that a server drops after an idle time are counted as dropped when they are
      more than one in a hundred of those (`load_worker_test`); fewer are told apart, and
      never called ordinary.
- [x] The summary of several shares has the processors, the share asked for beside the
      reached one, what is wrong with each row, and a row for one that was not reached.
- [ ] Its judges, for HTTP/1.1: a server on plain sockets with a set delay
      (`load_program_test`), and a simulated network with exact times
      (`load_worker_test`), a server that stands still for a second among them, which the
      closed loop hides and the open one shows.
  - [x] The law of a closed loop (connections = requests a second x time of each), and
        `wrk` on a quiet computer: a reader's figures agree with both
        (`benchmarks/suite/load/README.md`).
- [ ] A result as a file, and `compare` for two of them.
  - [ ] Two servers at the same share of their processors do not answer as many requests,
        so their times do not compare: `compare` has a second table, both at the lowest
        rate that each of them held (0285 item 4).

### 2. The contract, the database and the first two servers

- [x] The database (`database.py`, `data.sql`): schema and data from `contract.md`, a fresh
      copy for each run (0.15 s; the data are made once, in 5 s), both programs started and
      stopped by the suite, on loopback alone. They end when the suite is killed.
- [x] The conformance test (`conformance.py`, one to two minutes over all five ways, and
      planted faults in `servers/mutations.json`, each found by one case): every
      call and every failure of the contract against a running server, bodies compared
      byte for byte but for tokens, ids and times; what another server put into memcached
      is good; memcached, then PostgreSQL, stopped in the middle; the statements' texts
      and that each is prepared, from PostgreSQL's log. The contract is frozen as version
      1 since the first server passed.
- [ ] The server on ASP.NET Core, for Windows and Linux.
  - [x] On Linux: passes the conformance test over HTTP/1.1, HTTPS, HTTP/2 without TLS and
        with it, and HTTP/3 with MsQuic (2026-12-28), with the round trips to PostgreSQL that
        the contract allows. `servers/build.py` builds it with the SDK of Windows, so WSL
        needs no SDK.
  - [ ] On Windows: built, not run. A program in WSL does not reach 127.0.0.1 of Windows, so
        the conformance test needs a way there.
  - [ ] Its counters have no number of open connections, nor of requests that waited for a
        connection to memcached: neither client tells it.
- [ ] The server on Tokio, for Windows and Linux.
  - [x] On Linux: passes the conformance test over HTTP/1.1, HTTPS, HTTP/2 without TLS and
        with it, and HTTP/3 (2026-12-28), with the round trips to PostgreSQL that the
        contract allows.
  - [ ] On Windows: not built.
- [x] The conformance test over each version of HTTP, by a private curl that shares no code
      with any server, vtr's own included. It holds back what the databases answer, to
      count round trips and to let clients leave in the middle of a call. Without that
      curl HTTP/3 is told as not run.
- [x] Each of the two read once by somebody who has not written it (2026-12-28), with the
      questions "would an expert of this platform write it so, what did we leave slow, and
      what did we make special?" Both are what such a team writes; repaired, each with a
      case of the conformance test where it can be seen from outside: the backlog, orders
      whose clients go, a small pool or a hang of memcached, password hashes on the
      threads that answer, and threads of MsQuic on processors that the server was not
      given (`benchmarks/suite/processors.py`).
  - [ ] The load tool's side of the last: whoever starts ASP.NET Core's server for a run
        calls `processors.py` with its number once it listens and again after the first
        requests over HTTP/3, and a thread outside ends the run.
- [ ] The number of connections of each found ("How each server reaches its databases"),
      and the three counts of it on the page.
  - [ ] For Tokio also `--lent`, for each mix: how many of its connections are for orders
        alone. The usual quarter is a guess; with orders alone ASP.NET Core uses all 100.
  - [ ] Whether Tokio's `sign_in` and `sign_out` are better on the lent connections: their
        commits hold up the reads that share a connection with them.
- [ ] The page of these two, on Linux and on Windows, by TLS and in plain HTTP, with 5 %
      of sessions that memcached does not have, and the share that it measured.
  - [ ] A call without a token beside `/me`: Enyim, the memcached client that most
        programs on .NET use, starts five timers for each look-up and cancels none, and
        the difference of the two shows what it costs. After one timeout it also leaves
        memcached alone for some seconds, so that every token is asked of PostgreSQL.
  - [ ] It says of ASP.NET Core: MsQuic's version on each system (2.6.0 on Linux; Windows
        brings 2.5.12), and that MsQuic makes a worker for each processor of the machine
        however few it was given; that the contract's characters in JSON turn off the fast
        path of its serializer; that its Argon2id is libsodium's, with AVX-512 where the
        processor has it, and Rust's has AVX2.
  - [ ] It says of Tokio: one task receives for all connections of HTTP/3, as a usual
        service has it, which is a limit on many cores; a logout sends memcached two
        commands; and over HTTP/1.1 it closes a connection whose request body it has not
        read, so that a client which still sends a large one may miss the answer 413. That
        is hyper's way, and no scenario sends one.
- [ ] The second mix, `browse-login`, with a login in every 1,000 requests: what a
      password hash of 20 ms does to the answers beside it.

### 3. The two clients, as far as the shop needs them

- [ ] libraries/net/postgres (0285 item 7), which is there but for the open lines below.
  - [x] The protocol with its fuzz target, SCRAM-SHA-256 with PBKDF2 in `crypto`, and the
        database with a pool for each core (`postgres_random_test`: under faults by chance,
        what callers are told is what the server kept).
  - [x] A real PostgreSQL as its peer, killed, stopped and started under 60 callers
        (`postgres_outage_test`).
  - [ ] `when_all` over a span of tasks, in `coro`: TechEmpower's updates put up to 500
        statements into one transaction.
  - [ ] A real pgbouncer in between, in its transaction and its statement mode. It is not
        installed here; a made-up server tests the names.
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
- [ ] While developing: the server on 2 threads, the tool and the databases on 1 each,
      `GET /me` alone.
- [ ] The page of 1, 2, 4, 8 and 16 threads for each server, and how evenly vtr's threads
      were busy: `SO_REUSEPORT` divides connections by a hash, not in equal parts.

### 8. HTTP/2 and HTTP/3

- [ ] `web::h2` and `web::h3` for `web::serve`, on every core, and the shop with both; the
      other two servers have both.
- [ ] The three versions on one page for each server.

### 9. The rest of the two clients

- [ ] What decision 0285 items 7 and 8 name and the shop does not use; guides, examples and
      benchmarks of both.
  - [x] postgres: statements are given up at the server; guide, examples, `postgres_bench`.
  - [ ] postgres: the benchmark's numbers, on a quiet machine.
  - [ ] postgres: `words_into(why)` with a call, for the server's words of a refusal. (A
        number in `core::failure` costs hello_web 96 bytes without being used.)
  - [ ] postgres: TLS to the database; arrays in answers; numeric, uuid, date and time in
        their own forms.
  - [ ] TCP keepalive in the networks: a machine that loses its power under a statement is
        noticed only at the call's limit.

### 10. Hyper-V on every core

- [ ] On every core with one channel, its core handing frames to their owners.
- [ ] Subchannels in `hal/hyperv`, a channel for each core, tried on the simulated host,
      then on the real one. Begun only if a page shows that the one channel was the limit.

### Later, by itself

- [ ] The functions in which an image spends its time: the timer's interrupt notes where
      each core was, read over HTTP and named by `symbolize.py`; linked only when asked
      for. When a profile of an image is wanted that Windows and Linux cannot give.

## For the owner alone

- [x] What may be installed on this PC (the owner, 2026-12-28): "yes, install postgres,
      memcached, rust and the library packages". The question was "may I download and set
      up Postgres, memcached, Rust for Linux and the library packages for the Rust and C#
      servers?", all in one folder in WSL that can simply be deleted, without
      administrator rights; the Windows builds also put packages into their usual Rust and
      .NET folders. The folder is `~/.local/opt/vtr-bench`. The yes does not cover the
      table's rows for Rust on Windows and a .NET SDK for Linux, nor `perf`, a service, or
      anything that needs root (Claude's reading): each of them is asked for when it is
      needed.
- [x] MsQuic (the owner, 2026-12-28): "you may download MsQuic". Claude's reading: the
      table's row, from Microsoft's own package server, unpacked into the same folder
      without root or a new package source, and for ASP.NET Core's server alone.
- [x] A curl with HTTP/3 (the owner, 2026-12-28): "download and install a private build of
      curl with h3?", "or just build it". It is 8.24.0 from the releases of
      `github.com/stunnel/static-curl` (`linux-x86_64-glibc`), one static file with
      ngtcp2 1.26.0, nghttp3 1.19.0 and nghttp2 1.71.0, at `curl-8.24.0/curl` of the
      folder; `VTR_BENCH_CURL` names another. The system's curl is as it was.

  | What | Download | Where | For |
  |---|---|---|---|
  | PostgreSQL 16.16, memcached 1.6.24, `libevent` | 17.5 MB, 50 MB unpacked (Ubuntu's packages, taken apart into the folder) | WSL | from batch 2 on |
  | Rust 1.101 for Linux: compiler, cargo, standard library | 127 MB | WSL | Tokio on Linux |
  | the same version for Windows, beside the nightly that is there | not looked up | the user's `.rustup` | Tokio on Windows; the nightly 1.96 may do |
  | crates and packages of decision 0285 item 2 | not known before the first build | the folder; on Windows the user's caches | Tokio, ASP.NET Core |
  | .NET for Linux | none of its own: the Windows SDK publishes for Linux, and fetched the runtime as a package | the user's NuGet folder on Windows | ASP.NET Core on Linux |
  | MsQuic 2.6.0 for Linux | 2.8 MB, from Microsoft's packages | WSL | ASP.NET Core's HTTP/3 on Linux, batch 2 |

  What is there since 2026-12-28, pinned by its SHA-256. PostgreSQL ran on a Unix socket
  alone, from its packages taken apart (`initdb -L`, `LD_LIBRARY_PATH`), and took every
  statement of `benchmarks/suite/contract.md`; memcached answered on 127.0.0.1; `rustc`
  compiled a program. The folder has 0.7 GB, 0.6 of them Rust.

  | File | SHA-256 |
  |---|---|
  | `postgresql-16_16.16-0ubuntu0.24.04.1_amd64.deb` | `bf1f4e1f6b755ce4da092cfb0abe4ff997d3e72083f8232b6eaa1e20b1ad792c` |
  | `postgresql-client-16_16.16-0ubuntu0.24.04.1_amd64.deb` | `035f46ef7c74e717ee1136f6483640ddd7295b516086d5c1df9bf5f840044587` |
  | `libpq5_16.16-0ubuntu0.24.04.1_amd64.deb` | `d6277585db71a9e280b94129cd391df0f983c2dbc970da7c845e8f81e4cd6fe3` |
  | `memcached_1.6.24-1ubuntu0.3_amd64.deb` | `64cacd463443178cd2bdfad36e604295c860cfe6f835b76bc886b2ad802178d3` |
  | `libevent-2.1-7t64_2.1.12-stable-9ubuntu2.3_amd64.deb` | `8f358cc7ed3386eafe4a6be830d4b1552e35951466791c41e182d14850d9ff77` |
  | `rustup-init` for x86_64 Linux | `dd881cd289f588cae10e098b675fe77e2dc66cba7246a2ef2381f33a0f363c13` |
  | `channel-rust-1.101.0.toml`, which has the sums of Rust's parts | `b750ac42a1da37e4f7cb272b27926dccfd7832a5c502ec5706a4bb9c6e1f441f` |
  | `libmsquic_2.6.0_amd64.deb`, as in Microsoft's package index | `f4f035c674bc36deb43714fdfc26619b7e3c9bad886d36793ecac215d474bcf9` |
  | the archive of curl 8.24.0, as in its release | `64033a145eede3af9bf5eb91fdd1d6422b53cbb8d00f1c17aadeed55b6e937fd` |
  | `curl` in it | `3536115b687c1518019c2b2af3365115999ac64829eca341982947ac5829544f` |

- [ ] Whether there is a second computer for the tool and the database. Without one,
      nothing can be said about a server that has a whole machine.
- [ ] For batch 5: a way for the VM to reach the database, which opens a port of this PC
      to its virtual switch and needs a rule in the firewall.
- [ ] When a page is wanted as a result (first after batch 2): a time at which the suite
      may have the whole PC for some minutes. The owner can start it, or say yes to an
      agent's run.
- [ ] For batch 10: the installed runner gives a VM 8 processors at most.
