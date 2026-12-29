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

## What the page says of the two servers

- Of ASP.NET Core: MsQuic's version on each system (2.6.0 on Linux; Windows brings
  2.5.12), and that MsQuic makes a worker for each processor of the machine however few it
  was given; that the contract's characters in JSON turn off the fast path of its
  serializer; that its Argon2id is libsodium's, with AVX-512 where the processor has it,
  and Rust's has AVX2.
- Of Tokio: one task receives for all connections of HTTP/3, as a usual service has it,
  which is a limit on many cores; a logout sends memcached two commands; and over HTTP/1.1
  it closes a connection whose request body it has not read, so that a client which still
  sends a large one may miss the answer 413. That is hyper's way, and no scenario sends
  one.
- Enyim, the memcached client that most programs on .NET use, starts five timers for each
  look-up and cancels none. The difference of `/me` and a call without a token shows what
  it costs. After one timeout it also leaves memcached alone for some seconds, so that
  every token is asked of PostgreSQL.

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