# 0285: A benchmark suite: one application on three platforms, and the load on it

- Status: proposed
- Date: 2026-12-28
- Phase: 12r
- Governs: `benchmarks/suite/`, `libraries/net/postgres/`, `libraries/net/memcached/`

## Context

The owner asked on 2026-12-28 for a load tool and one REST application on vtr, Tokio and
ASP.NET Core, as "our primary suite to compare performance against other implementations"
and "to collect traces from for optimization". Their words are whole in
`plan/phase-12r-benchmark-suite.md`. Every choice below is Claude's.

The same day the owner added: "make sure the benchmark avoids eating up 100% system CPU
while in deevelopment. i don't want the host system to lag out." Then: "the cap needs to
be 4 threads. i have 16 cores and 32 threads. 16 threads will just take the full CPU. be
smarter." And: "note the 4 threads are just while you're developing it. it's not a hard
limit for the tool." So the 4 threads are a rule of phase 12r for its agents, and item 12
is what the tool does.

What was there: decision 0030's comparison of one small answer over HTTP/1.1, with `wrk`,
on Linux, closed loop only. `wrk` speaks neither HTTP/2 nor HTTP/3 and has no set rate.

Decision 0261 has already made what the application needs to be one source: a program
written over `net::network` serves with `web::serve` on Linux, on Windows and in an image
on Hyper-V (`hal/hyperv-board/examples/clipboard.hpp` does). It serves HTTP/1.1, on one
core.

## Alternatives

**The load tool.**
- `wrk`, `wrk2`, `h2load` and others together. Nothing to write; but three tools measure
  in three ways, none checks the answers of this application, and none finds the rate for
  a share of the CPU.
- One in Rust or C#. Independent of what it measures; but it is a second program to
  maintain in a language that the tree does not have, and it is one of the competitors.
- One in C++ on vtr (chosen). It runs on both systems, and is fast enough to be checked
  against `wrk`. The price: a fault of `http2` or `quic` can hide on both sides, so
  item 6.

**The servers of vtr.**
- On `web-host`, as hello-web. It has all three versions of HTTP, but no Windows host, one
  executor on each host, and phase 12i is redrawing it.
- By hand from `http`, `http2` and `quic`, as `multicore-http`. Fast to do; it would
  measure a program that nobody is told to write.
- On `web::serve` (chosen), whose missing parts (every core, HTTP/2, HTTP/3) are wanted by
  its users anyway (phase 12m's item of `web-server`).

**Pipelining in the PostgreSQL client.** One request to a connection at a time needs a
connection for each request in flight, or the rest wait. Many requests on one connection
need fewer, and a slow one holds up those behind it. The second is chosen, as
`tokio-postgres` does, and transactions keep a connection to themselves. `Npgsql` has
turned away from it in version 11, so the suite measures which is better here (item 13).

## Decision

- **1. One contract.** `benchmarks/suite/contract.md` says the calls, bytes, statements,
  data and limits. A conformance test asks every server the same things and compares the
  answers with the contract and with each other. A server that fails it is not measured.
- **2. Each server is what its platform's people would write.** ASP.NET Core: minimal APIs
  on Kestrel, `Npgsql`, `System.Text.Json` with generated code, `EnyimMemcachedCore`,
  `NSec.Cryptography` for Argon2id (the platform has none). Tokio: `axum` on `hyper`,
  `tokio-postgres`, shared for single statements and lent by `deadpool-postgres` for
  transactions, `serde_json`, `memcache-async`, `rustls`, `argon2`, `mimalloc`; `quinn`
  with `h3` for HTTP/3; `askama` 0.16.1 for the page of TechEmpower's fortunes and `moka`
  0.12.16 for its cached rows (the owner, 2026-12-29, asked about these two: "You can use
  those rust packages. The Tokio and ASP servers should be written with high perf
  idiomatic design that those projects would consider a fair implementation."). vtr:
  `web::serve` and the two clients of items 7 and 8. For the rows of TechEmpower's tests
  the owner said the same day, asked about the package RazorSlices: "You may use whatever
  idiomatic packages you want. ASP has implemented techempower so you should probably do
  exactly what they're doing for the best perf comparison". Claude's reading: for these
  rows the two servers are programs of their own after the projects' entries there, and
  the shop stays as it is. ASP.NET Core's has `Npgsql` 10.0.0 (without the entry's
  multiplexing, with which some requests were never answered here), `Dapper` 2.1.66 and
  `RazorSlices` 0.9.5; Tokio's has `yarte` 0.15.7, `quick_cache` 0.6 and `tower-http` 0.6.
  That Tokio's threads there share a port and little else is the owner's yes of the same
  day: "Tokio sharing a port among 4 mini servers is fine if that is their design." The
  alternatives for the shop were the hand-tuned entries of public benchmarks, which nobody
  would maintain, and an ORM on each side, which measures the ORM. ASP.NET Core's entry
  has one, a small one, so its rows have it too, and the page says so.
- **3. Closed loop, and open loop.** Without a rate, each place (a connection times its
  requests at once) sends its next request when it has its answer: the most the server
  can do. With a rate, requests come at random moments that are drawn beforehand
  (exponential gaps, a fixed seed), as from many people who do not know each other. A
  request that finds no free place waits, and its latency counts from the moment it was
  due. So a server that stops for a second is seen by all that were due in it. The
  alternative, even gaps, hides queues that real visitors make.
- **4. The rate for 25, 50 and 75 % of the CPU is found, then held.** The share is the CPU
  time of the server's process over the time of the processors that it was given. The tool
  begins at that part of the uncapped rate, corrects it in short steps until the share is
  within 2 points, and then measures at a rate that does not move. The page shows the
  share that was measured. Steering the rate during the measurement would mix its own
  swings into the latency. Because a faster server gets a higher rate that way, each table
  also has all servers at one rate, the lowest of them.
- **5. How the share is read.** Linux: the process's times in `/proc`. Windows:
  `GetProcessTimes`. An image: each core's time outside its idle wait, asked over HTTP.
  Beside it the use of the server's processors as the system counts it, since a kernel
  does some of a server's network work in nobody's name.
- **6. The tool is checked by others.** Against `wrk` on HTTP/1.1, uncapped; against a
  small server in C on plain sockets that answers after a set time; and on a simulated
  network, where the right percentiles are known by arithmetic. HTTP/2 and HTTP/3 are
  checked for correctness against the other two platforms' servers, which share no code
  with vtr. When the tool's own processors are over 70 % busy, or its requests leave late
  for a reason of its own, the row says that the tool may be the limit; when the
  database's are over 90 %, that the database is.
- **7. PostgreSQL's client** is libraries/net/postgres: protocol 3.0 without I/O below,
  and above it a `database` made from a network in one line, whose rows are the program's
  own structs. SCRAM-SHA-256; prepared statements, kept for each connection by their text;
  binary values; pipelining; a transaction as an object, which only an awaited `commit()`
  keeps and whose end undoes it (as an object it can be awaited beside other calls, and
  its commit can leave with its statements: one round trip); a pool that grows to the
  number that the program sets for all its cores and never past it, so that fewer than
  cores are refused; without a number, 16 or two for each core. When all are busy
  a statement goes behind those already on a connection. A transaction waits for a
  connection, until its token or time limit ends that. This is not decision 0124's
  forbidden wait: no memory is waited for but another request's work in the database,
  whose own limit on connections it is. A stopped statement asks the server to cancel
  only when nothing else that is wanted shares its connection; else its answer is read
  and dropped. What was sent and got no answer is `maybe_done`, unless the statement is
  seen to read only.
  Left out: TLS to the database, passwords in clear or by MD5 (refused), COPY, LISTEN,
  replication, cursors, `numeric`.
- **8. memcached's client** is libraries/net/memcached: the meta commands of version 1.6
  (`mg`, `ms`, `md`), pipelined over one connection for each core, a protocol layer
  without I/O below. A server that is away is a miss and is counted. Left out: several
  servers, SASL, the binary protocol, counters, compression.
- **9. Every core, in one call.** A program for `net::run` is started once on each core by
  a second function beside it, each with a network, a table and clients of its own
  (decision 0029). What differs is below: `SO_REUSEPORT` on Linux; on Windows, which has
  no such thing for TCP, one listener that hands its connections out in turn; in an image
  the adapter's channels, or until those are there one channel whose core hands frames to
  their owners as `multiqueue-http` does. `web::threads{4}`, as wanted in 12m, would leave
  the program's own objects shared between threads.
- **10. The other programs are tools for development.** Nothing of them is linked into
  vtr, in the tree, or needed to build or test it: PostgreSQL (the PostgreSQL licence),
  memcached (BSD), Rust and the crates of item 2, .NET and the packages of item 2, MsQuic
  on Linux. Versions are pinned: crates and packages by their lock files in the tree, the
  rest by a list with checksums. They go into one folder of the user's that can be
  deleted. What is missing is named, and its rows are left out.
- **11. A result is a file.** JSON with the histograms, the machine, versions, commits,
  placement and load average; a page is made from it. Two files are compared by the
  medians of their runs. Where the ranges of the runs overlap the answer is "not told
  apart". A row that vtr loses is shown like one that it wins.
- **12. The suite uses the threads that it was started with, all of them, and leaves
  nothing running.** By default a quarter for the server, a quarter for the tool and half
  for the databases; options change each. It has no cap of its own: a primary suite must
  be able to use the whole machine. It prints what it will use before it starts, and never
  widens the affinity that it was given, so that a bound shell bounds a whole run; a page
  from such a run says that it was bound. The means are a systemd unit of the user in WSL,
  which has to be told the affinity, and a job object on Windows; both also end every
  program when the suite is gone, however it went. The alternatives: a small default,
  which gives who wants a result a number that means little; and `taskset` alone, which
  leaves the databases running after a crash.
- **13. How a server reaches its databases is shown, and is no hidden advantage.** Each
  server uses what its own client library offers, with as many connections to PostgreSQL
  as suit it best, up to 100, found by the same short runs for each. The page has the
  connections in use, the statements sent behind another, and the requests that waited.
  The alternative, one small number for all, would have made servers that lend a
  connection wait where vtr does not.
- **14. Part of the sessions is not in memcached.** 5 % of the requests carry one that
  only PostgreSQL has, and the page shows the share that memcached counted. Without them a
  run of ten seconds would find nearly all in memcached, and the owner's "then in
  Postgres" would never be measured. A second mix has a login in every 1,000 requests;
  more would measure the password hash and nothing else.

## Consequences

- vtr gets a PostgreSQL and a memcached client, which phase 12h's "TechEmpower's
  benchmarks" needs too, and a server on every core for any program.
- Two languages more in the tree, in benchmarks/suite/servers alone. No tier builds
  them; the suite does.
- On one machine the database and the tool take processors from the server. So a run on
  one machine compares servers on some of its cores, and no more (12r, "What is never
  claimed from one machine").
- Revisit item 2 when a platform's usual choice changes, with a new version of the
  contract if the bytes or statements change.

## Evidence

- The source, read 2026-12-28; the table in `plan/phase-12r-benchmark-suite.md` has what
  stands. Nothing was built or measured for this record.
- Item 12, in WSL on 2026-12-28, by `systemd-run --user` without root: the unit had the
  processor quota, the memory limit and no swap as asked; its program saw 2 processors; a
  child in a session of its own was gone after the unit's end; a time limit of 2 s ended a
  longer program. The limits were read back, not loaded. The user's systemd had all 32
  processors while the shell had 4.
- Item 12 as built, 2026-12-30: no unit. The kernel ends each program when the one that
  started it has gone, and a job object does so on Windows. `kill -9` and each other end
  that was tried left nothing
  ([cells](../../plan/adhoc/phase-12r-details.md#how-every-program-is-to-end-with-the-suite)).
- Item 13: [`tokio-postgres`](https://docs.rs/tokio-postgres/latest/tokio_postgres/),
  "Pipelining happens automatically when futures are polled concurrently";
  [Npgsql 11](https://www.npgsql.org/doc/release-notes/11.0.html), "The experimental
  multiplexing mode has been removed";
  [`memcache-async`](https://docs.rs/memcache-async/latest/memcache_async/ascii/struct.Protocol.html),
  whose calls need the connection for themselves. `EnyimMemcachedCore`'s limits (100
  connections, 100 ms) are from its source; that it lends is taken from its pool.
- Why a run on one thread is no comparison: [garbage collection in
  .NET](https://learn.microsoft.com/en-us/dotnet/standard/garbage-collection/workstation-server-gc),
  the server kind is not used on one logical processor.
- crates.io and nuget.org, 2026-12-28: `axum` 0.8.9, `tokio-postgres` 0.7.19,
  `deadpool-postgres` 0.15.0, `memcache-async` 0.10.1, `argon2` 0.6.0, `quinn` 0.11.12,
  `h3` 0.0.9 (its number says how settled it is), `Npgsql` 11.0.0, `EnyimMemcachedCore`
  3.5.2, `NSec.Cryptography` 26.4.0. That `Npgsql` 11 runs on .NET 10 is not checked.
- [Winsock
  IOCTLs](https://learn.microsoft.com/en-us/windows/win32/winsock/winsock-ioctls):
  `SIO_CPU_AFFINITY` lets several UDP sockets share a port, divided by the adapter's hash.
- [QUIC in
  .NET](https://learn.microsoft.com/en-us/dotnet/fundamentals/networking/quic/quic-overview):
  MsQuic comes with .NET on Windows 11, and is a package of its own on Linux.
