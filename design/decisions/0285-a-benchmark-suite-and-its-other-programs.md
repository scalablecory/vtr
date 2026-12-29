# 0285: A benchmark suite: one application on three platforms, and the load on it

- Status: proposed
- Date: 2026-12-28
- Phase: 12r
- Governs: `benchmarks/suite/`

## Context

The owner asked on 2026-12-28 for a load tool and one REST application on vtr, Tokio and
ASP.NET Core, as "our primary suite to compare performance against other implementations"
and "to collect traces from for optimization". Their words are whole in
`plan/phase-12r-benchmark-suite.md`. Every choice below is Claude's.

The same day the owner added: "make sure the benchmark avoids eating up 100% system CPU
while in deevelopment. i don't want the host system to lag out." Item 12 answers it; its
numbers are Claude's.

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
connection for each request in flight, and at 32 connections the rest wait. Many requests
on one connection need fewer, and a slow one holds up those behind it. The second is
chosen, and transactions keep a connection to themselves.

## Decision

- **1. One contract.** `benchmarks/suite/contract.md` says the calls, bytes, statements,
  data and limits. A conformance test asks every server the same things and compares the
  answers with the contract and with each other. A server that fails it is not measured.
- **2. Each server is what its platform's people would write.** ASP.NET Core: minimal APIs
  on Kestrel, `Npgsql`, `System.Text.Json` with generated code, `EnyimMemcachedCore`,
  `NSec.Cryptography` for Argon2id (the platform has none). Tokio: `axum` on `hyper`,
  `tokio-postgres` with `deadpool-postgres`, `serde_json`, `memcache-async`, `rustls`,
  `argon2`, `mimalloc`; `quinn` with `h3` for HTTP/3. vtr: `web::serve` and the two
  clients of items 7 and 8. The alternatives were the hand-tuned entries of public
  benchmarks, which nobody would maintain, and an ORM on each side, which measures the
  ORM.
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
  binary values; pipelining; transactions as a function that ends in a commit, or by a
  throw in a rollback; a pool that grows to the number that the program sets. When all
  are busy a statement goes behind those already on a connection. A transaction waits for
  a connection, until its token or time limit ends that. This is not decision 0124's
  forbidden wait: no memory is waited for but another request's work in the database,
  whose own limit on connections it is. A stopped statement asks the server to cancel
  only when nothing else shares its connection; else its answer is read and dropped.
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
- **12. A run has a budget, and the suite enforces it.** All programs of a run together,
  on both sides of the border between Windows and WSL, get 4 processors without options,
  and at most half of the machine's with `--full`; more only by an option that names the
  number, which an agent uses after the owner's yes to that run. Memory and time are
  bounded too, and whatever ends the tool ends all that it started. The means are a
  systemd unit of the user in WSL and a job object on Windows, since the kernel then keeps
  the limit when a program does not. Turned down: `nice` alone, which Windows does not see
  from inside WSL; `taskset` alone, which a program can undo and which ends nothing; and a
  note in the guide. The price: a page shows a server on few cores, at low priority, which
  can make its slowest answers slower when the computer is in use. The page says both.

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
  longer program. The limits were read back, not loaded. The job object is not tried.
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
