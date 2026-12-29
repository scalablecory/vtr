# Phase 12r: the detail of its long items

From [the plan](../phase-12r-benchmark-suite.md).

## Which key files a server takes

One rule for a server's certificate (`web::from_files`) and for the secrets of decisions
0279 and 0282. Refused now, though ordinary:

- root's key with 0640 and the server's group;
- a container's secrets, which are root's with 0440 or 0444;
- systemd's `LoadCredential`.

Proposal (the PC lead, 2026-12-29): a file that belongs to root and that only root can
change is served when our group can read it, with a line that says who else can. One that
everybody can read stays refused, except in a folder that systemd or the container names
for it, if that can be known surely.

It needs a fresh reader when it is code. Until then the refusal says what helps for whose
file (`mend_of` in `hal/linux/net-linux/src/secret_file.cpp`).

## One server after another at one port

On every core, as a set-up page before the real one: a core that comes back early joins the
server that others still have, or `serve` throws. Proposal: the n-th `serve` at an address
on one core belongs to the n-th on the others. One core's end as the end of all was built
without that and taken out (decision 0289 item 19).

## Not tried on every core

`web::serve` and `net::run_on_every_core`; a reader's list and the author's.

- On either system: https under load on several cores; `web::found_as` with real threads;
  memory that runs out while it serves; more than 8 cores (`net_linux_cores_test` and
  `net_windows_cores_test` ran on 8 by hand, 2026-12-29).
- On Windows: Ctrl-C while connections are dealt out; https while cores end or fail; a job
  that allows some processor groups only; and, for want of the machine, more than 64
  processors, which Windows puts into groups. `net::usable_cores` follows its documents
  there.

## The standard for the two other servers

The owner, 2026-12-29, asked about askama and moka: "You can use those rust packages. The
Tokio and ASP servers should be written with high perf idiomatic design that those
projects would consider a fair implementation."

The same day, asked about RazorSlices: "You may use whatever idiomatic packages you want.
ASP has implemented techempower so you should probably do exactly what they're doing for
the best perf comparison".

Claude's reading: packages for these two servers need no more questions; a newer Rust or
.NET itself does. The standard for the shop is in `benchmarks/suite/contract.md`: what
somebody who runs it in production would write, judged by the projects' own guidance. For
the rows of TechEmpower's tests each server gets a mode of its own that follows the
project's entry there, with settings that a usual service would not have (the item in
phase 16). The answers and the work in the databases stay the same for all.

## What the page says of the two servers

- Of ASP.NET Core: MsQuic's version on each system (2.6.0 on Linux; Windows brings
  2.5.12), and that MsQuic makes a worker for each processor of the machine however few it
  was given; that the contract's characters in JSON turn off the fast path of its
  serializer; that its Argon2id is libsodium's, with AVX-512 where the processor has it,
  and Rust's has AVX2. On one processor .NET leaves out its garbage collector for servers.
  Npgsql 11 no longer has multiplexing, which TechEmpower's entry used with version 10. It
  runs on .NET 10, the release with long support, though 11 is out.
- Its `/fortunes` is a Razor component, the way that comes with the platform;
  TechEmpower's entry uses the package RazorSlices, which is made for speed. The row says
  so until the mode that follows that entry is there.
- Of both: each password hash takes 19 MiB anew from the system's or the allocator's
  memory, where vtr keeps its own.
- The connections to PostgreSQL and the other settings with which each server was
  measured. They are the ones with which it is fastest, looked for in the same way for
  each: `benchmarks/suite/connections.py`.
- Of Tokio: one task receives for all connections of HTTP/3, as a usual service has it,
  which is a limit on many cores; a logout sends memcached two commands; and over HTTP/1.1
  it closes a connection whose request body it has not read, so that a client which still
  sends a large one may miss the answer 413. That is hyper's way, and no scenario sends
  one.
- Enyim, the memcached client that most programs on .NET use, starts five timers for each
  look-up and cancels none. The difference of `/me` and a call without a token shows what
  it costs, so the page is to have that call beside `/me`. After one timeout it also
  leaves memcached alone for some seconds, so that every token is asked of PostgreSQL.

## Open in the two servers

**A client that leaves Tokio's server while it writes.** When its request was a sign-in,
a sign-out or `/updates`, the pool gets a connection back that still owes an answer. The
next one that writes waits behind it, and `behind` does not count that (`Store::write`;
found by reading, 2026-12-29, not tried).

**Not explained, on Windows** (2026-12-29, all with other work on the PC, none compared
with an older commit):

- `test_password_hashes_hold_up_no_other_call`: one call beside the hashes took as long as
  they, 0.5 and 2 s. Tokio's server: in 1 whole run and in 1 of 12 runs of the case alone.
  Since the case makes its connection before the hashes come, 24 of 24 passed; so a new
  connection behind 100 others is the likely place, and not the cause. ASP.NET Core's
  server failed the changed case once, in the run without a mutation before entry 33 of
  `servers/mutations.json`, whose output nobody read, and then passed 6 of 6. That entry
  has no verdict since.
- ASP.NET Core over HTTPS, a wrong password against an unknown email: failed in 1 whole
  run, where ten times the unknown email took less than half of ten times the wrong
  password (474,531,880 cycles against 1,040,675,060). Alone the case passed 29 of 30
  times.
- The 30th of these ended without a verdict: neither passed nor failed was printed, and
  its output was not kept. The message of commit 8eec6bba9 speaks of "none of 29 since"
  and leaves this run out.

The case of the two passwords compares measured work, so on a busy computer it may fail by
itself. When it does so in a quiet hour, that is a finding about the server.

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

## Who gets which processors

On 8 of the PC's 16 cores, one thread of each: server 0,2, tool 4,6, databases
8,10,12,14. The databases have time to spare and the server has not, so the numbers are
the server's. With 0,2,4,6 / 8,10 / 12,14 the databases on Tokio were full (89 %), and the
server had 66 % idle.

Processor time for a request, server and databases, in the best stretches of runs on
2026-12-29 (HTTP/1.1, 64 connections, a busy computer, so to be measured again):

| | `browse`: server | databases | `me`: server | databases |
|---|---|---|---|---|
| Tokio | 51 us | 75 us | 25 us | 12 us |
| ASP.NET Core | 111 us | 85 us | 67 us | 18 us |

### The same on all 16 cores, which needs the owner's yes

Two processors for a server say nothing of many cores. By these times, one thread of each
core:

| | Server | Tool | Databases | Tokio's databases then |
|---|---|---|---|---|
| `browse` | 4 cores: 0-6 | 4: 8-14 | 8: 16-30 | 70 % busy at 74,000 a second |
| `me` | 6: 0-10 | 6: 12-22 | 4: 24-30 | 71 % busy at 230,000 a second |

(Even numbers alone.) The databases are the limit when the server gets more. For `browse`,
5 cores with 3 for the tool leave them at 87 %: so with this shop 4 cores of a server are
the most that this PC can fill, twice what 8 cores show. `me` goes to 6. What shows more
cores than that is a test without databases (`plaintext`, `json`), 10 for the server and 6
for the tool. All of it takes for granted that PostgreSQL does twice as much with twice
the cores. Orders wait for one log, so that may not hold: the first two starts tell, since
the report names who was full.

Minutes: 4 to try each division, and a minute for each start. Ten starts of three servers
are 30 for `browse`, 30 for `me` and 30 for `plaintext`: **1 h 45 min in all, or 35 min
for `browse` alone.** Each core has a program of the suite on it meanwhile. The second
thread of each is left to the owner, who will feel it: whoever uses the PC in that time
also spoils the numbers.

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
