# TechEmpower's entries of ASP.NET Core and axum, and what we would take over

For the item "These rows as the projects' own entries at TechEmpower have them" in
[phase 16](../phase-16-performance-loop.md). A proposal of Claude's, before any code. Read
on 2026-12-29 at one revision of `TechEmpower/FrameworkBenchmarks`, the last of its
`master`: 57d92fbec6f8fd7431bc77326dd0484e60c96e20 (2026-03-23). Nothing here was built or
measured; what an entry does is from its source.

## What they do

**ASP.NET Core, `frameworks/CSharp/aspnetcore/src/Minimal`.** .NET 10, Npgsql 10.0.0,
Dapper 2.1.66, RazorSlices 0.9.5.

**axum, `frameworks/Rust/axum`** (called Axum below). Not one program but several, each
for some tests: `axum` (no database), `axum-pg`, `axum-pg-pool`, `axum-sqlx` and two for
MongoDB. Rust 1.91; Tokio 1.48.0, axum 0.8.7, hyper 1.8.1, hyper-util 0.1.18,
tokio-postgres 0.7.15, deadpool-postgres 0.14.1, yarte 0.15.7, quick_cache 0.6.18,
mimalloc 0.1.48. `simd-json` is there and off.

| Test | ASP.NET Core Minimal | axum |
|---|---|---|
| `/plaintext` | returns a string | returns a static string |
| `/json` | an anonymous object, serialized without generated code | `Json` with serde_json |
| `/db` | Dapper, a pooled connection | one statement on the connection of its thread |
| `/queries` | each row waits for the one before: 20 round trips for 20 rows | all at once on that connection |
| `/updates` | reads as `/queries`, then one `update` with two `unnest` | reads all at once, then one `update` with `unnest` |
| `/fortunes` | Dapper, sort, a RazorSlices page | read as a stream, sort, a yarte page |
| `/cached-queries` | has none (Platform has: .NET's `MemoryCache`, filled at the start) | `axum-sqlx` alone: quick_cache, filled at the start from `world` |

**Settings, ASP.NET Core:** no logging at all; `AllowSynchronousIO`; an HTML encoder that
lets Katakana, Hiragana and the long dash through. In its image
`DOTNET_GCDynamicAdaptationMode=0`, `DOTNET_ReadyToRun=0` and
`DOTNET_HillClimbing_Disable=1`. Its connection string: `Maximum Pool Size=18`,
`Enlist=false`, `Max Auto Prepare=4`, `Multiplexing=true`, `Write Coalescing Buffer
Threshold Bytes=1000`, no TLS. `dotnet publish -c Release` with no further options. Inline
scheduling is in Platform alone, not in Minimal.

**Settings, axum:** `axum` and `axum-pg` start a runtime of one thread for each processor,
each with a listener of its own on the same port (`SO_REUSEPORT`, backlog 4096) and, in
`axum-pg`, one connection to PostgreSQL. The others have Tokio's usual runtime and 56
connections. HTTP/1.1 through hyper-util's builder with `pipeline_flush` for every test,
`TCP_NODELAY`, a `Server: Axum` header. Fat LTO, one codegen unit,
`-C target-cpu=native`, mimalloc.

**Newer than ours:** nothing. We have .NET 10, and Rust 1.96 on Windows and 1.101 on
Linux.

## What is different here, and what we do

| Theirs | Ours | What we do |
|---|---|---|
| **A listener and runtime for each thread** (axum) | one listener, one runtime | theirs, on Linux. The page says in a sentence that the threads share the port, and neither the connections that come in, nor their work, nor a connection to PostgreSQL. Windows has no `SO_REUSEPORT`: there Tokio's usual shared runtime with the rest of their settings, named on the page. The shop keeps the usual one on both |
| **Npgsql 10 with multiplexing** | Npgsql 11, which has none | 10.0.0 for these rows. One project cannot have both versions, so ASP.NET Core gets a second program, not a mode. By its source (`NpgsqlCommand.cs` at v10.0.0) each command still ends with a Sync of its own. Later: without multiplexing ("Seen while the programs were written") |
| **Dapper**, a small ORM | "No server has an ORM" (`techempower.md`, 0285 item 2) | take it, and change that sentence: it is what their entry has. The page names it, for vtr and axum have none |
| **20 round trips for `/queries`** (ASP.NET Core) | `techempower.md` allows 1, and 2 for `/updates` | keep ours, one batch with a Sync after each statement (`EnableErrorBarriers`), named on the page. A comment in Platform calls a batch "not permitted"; the project's rule 7 permits pipelining, and "each query must be separated by a Sync message". axum's entry sends its reads together too |
| **`update` without a lock on the rows** | `renew` locks them in order | keep ours: updates waited for each other here until PostgreSQL ended one |
| **Minimal's `/updates`** answers other pairs than it writes: it sorts the ids and keeps the rows as they were | the answer is what is kept | keep ours |
| **axum's `/updates`** may draw an id twice | all ids differ | keep ours |
| **No `/cached-queries` in Minimal** | `MemoryCache`, misses read from `cachedworld` | `MemoryCache`, as Platform has it, filled at the start; misses still read, and a limit of its size, which Platform has not |
| **quick_cache**, filled from `world`; a row that is missing is `null` | moka, misses read from `cachedworld` | quick_cache, filled at the start from `cachedworld`, misses still read |
| **sqlx** for that test alone | tokio-postgres | keep ours: with a full cache no statement is sent |
| **yarte** | askama | yarte, if its page passes ours. Its template engine is part of what they chose |
| **RazorSlices** | a Razor component | RazorSlices 0.9.5 with their encoder |
| **Older crates** | Tokio 1.55.1, axum 0.8.9, hyper 1.13.1, tokio-postgres 0.7.19 | keep ours. Their README names the most recent versions as a principle |
| **`target-cpu=native`** | not set; vtr's build has it no more than ours | take it for these rows, and vtr's build for them gets `-march=native`; .NET's compiler does so by itself. The shop stays without |
| **No logging, `AllowSynchronousIO`, the three `DOTNET_*` variables** (ASP.NET Core); **`pipeline_flush` for every test** (axum) | warnings are logged, none of the others is set; `--pipeline-flush` for `/plaintext` alone | take them all, for these programs only |
| **A failure ends in a panic** or 500 | 503 `busy` | keep ours: the contract's limits and failures hold for every row |
| **`/queries/20`, `?q=20`** | `?queries=20`, `?count=100` | keep ours |
| **HTTP/1.1 without TLS alone** | five ways | their settings for HTTP/1.1; the other ways as in the shop, and the page says that no entry has them |
| **18 connections** (ASP.NET Core), **one for each thread** or 56 (axum) | at most 100, looked for | the best of a search that has theirs in its list: 18, and one for each processor |
| **PostgreSQL 18**, 2,000 connections, `synchronous_commit = off`, `wal_level = minimal`, `work_mem = 64MB` | PostgreSQL 16, 110 connections, commits wait for the disk; `shared_buffers = 256MB` in both | keep ours for all three servers; `techempower.md` names them for the page but for the version and `work_mem`, which I add |

## The shape

- **ASP.NET Core:** a second project beside the shop, with only these seven calls.
- **Tokio:** a second binary in the same crate, so that the shop's program does not
  change.
- `conformance.py --part techempower` holds for both. The shop's programs keep their
  seven calls until the new ones pass, and the page then takes these rows from the new.
- Written anew after theirs. A file that takes lines over names the source, its revision
  and the licence: their repository is under a BSD licence of three clauses, and the files
  of Minimal say Apache 2.0, (c) .NET Foundation.
- The page names both entries with the revision above; that ASP.NET Core also has
  Platform there, which answers without routes; and what differs from the shop's mode.

## Decided

On 2026-12-29, the first by the owner and the others by the lead; the table has the
answers:

1. **One runtime for each thread in Tokio's rows**, as axum's entry has it: "Tokio sharing
   a port among 4 mini servers is fine if that is their design." In their entry
   `/cached-queries` is in the program with the shared runtime (`axum-sqlx`); ours is one
   program, so that row has a runtime for each thread too, over one cache.
2. **Dapper**, and `techempower.md`'s sentence that no server has an ORM changes with it.
3. **`/queries` of ASP.NET Core stays one batch**, as long as a Sync is behind each
   statement.
4. **`target-cpu=native`** for these rows, for vtr as well.

The rest is built as the table says.

## Seen while the programs were written

The lead decided the first four on 2026-12-29. The first was seen in runs, the others by
reading:

- **A client that times out in `test_many_updates_at_once_all_end`** (`conformance.py
  --part techempower`) is Npgsql 10's multiplexing, not chance: `Multiplexing=true` in
  `servers/aspnet-techempower/Program.cs` brings it back, seen with 32 clients that ask
  for 100 rows. Requests wait for good while all of PostgreSQL's connections are idle.
  Trials of 64 clients with 400 requests each for 20 rows, 25,600 in all:

  | | processors | with multiplexing, short of 25,600 | without |
  |---|---|---|---|
  | our variants of `/queries`: together or one by one, prepared at the first use, the fifth or never | 8 | 9 of 9 runs | 0 of 2 |
  | ours, one by one | 3 | 0 of 2 | 0 of 1 |
  | the entry's own `/queries` | 3 | 3 of 8 | 0 of 3 |
  | the entry's own `/updates` | 3 | 2 of 8 | 0 of 3 |

  In the last two rows the first five runs were given up after 24 s, 2 to 4 s of them
  without an answer; in the later ones that stopped short, two of `/queries`, a whole
  minute had passed. So these rows have `Multiplexing=false`, and one batch with a Sync
  behind each statement. Where in Npgsql the fault is, is not known, and it is reported to
  nobody. Without multiplexing Npgsql would reset a connection between two requests, which
  it does not do with it: `No Reset On Close=true` keeps that.

- **`/updates` with one connection for each thread** would wait for the disk at each
  commit here, where theirs has `synchronous_commit = off`. So these rows get PostgreSQL
  with TechEmpower's settings, for all servers, and each server its entry's own number of
  connections, without a search (`benchmarks/suite/techempower.md`, "Its PostgreSQL").
  This takes the place of the last two rows of the table above, but for the version. vtr
  has no entry: its number is looked for over these database calls, and until then it is
  the shop's. Later the same day: ASP.NET Core's is looked for too, by the same rule,
  since the entry's 18 goes with its multiplexing (an independent reader's finding, and
  the lead's decision).
- **quick_cache with their limit of 10,000** drops rows here: it divides the limit over
  its shards, which fill unevenly (read in its source). Their entry answers `null` for
  such a row, and ours would read it again. So the limit is 20,000, and the page says why.
- **The other ways (HTTPS, HTTP/2, HTTP/3) on Linux** have a listener for each thread too.
  A client of HTTP/3 whose address changes can reach another thread, which does not know
  its connection, and loses it. Accepted for these rows, and the page says it. The shop
  keeps one shared listener on several processors.
- **HTTP/3 while Tokio's threads start.** Each UDP socket that joins makes the system
  choose among them anew, and a handshake under way then goes to a thread that does not
  know it: the client waits for nothing. Seen once in a run of `conformance.py`, and at
  will with the threads started 0.3 s apart and eight clients that ask meanwhile (16
  requests lost in three starts, each beside a join). So every thread has its UDP socket
  before one of them opens a port of TCP.
- `Auto Prepare Min Usages=1` is ours: a statement is prepared at its first use, not at
  its fifth.
- The idle limit of 120 s and the orderly end are the shop's, for every row.
- The shop's own seven calls in Tokio and ASP.NET Core go once the new programs pass.
