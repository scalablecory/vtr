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

And on 2026-12-29, when a comparison of nearly three hours was about to start, and then
about the order of the work:

> Lets not waste time run ing a benchmark that well just rerun later. That is 2hr. You need to be testing that it works fully, not partially, before you start getting numbers. The plan has the other lead also getting numbers too.

> Re evaluate your focus. [...] Get these benchmarks ready.

Claude's reading: no measuring and no tuning until every server, protocol, system and
scenario runs for a few seconds in one check. What the check shows missing is the work.

The rest of this file is Claude's reading, by an agent and the PC lead, but where the
owner is named.

- Tokio is a Rust runtime, so its server is in Rust. "Two in C++" is taken as a slip.
- The bullets are the scope. What is added is what they cannot do without: a client for
  PostgreSQL and one for memcached, a server on every core, and HTTP/2 and HTTP/3 where
  `web::serve` has none.
- "H2 and H3 are needed too, as well as HTTPS." (the owner, 2026-12-28, when told that the
  load tool speaks plain HTTP/1.1 only). Claude's reading: in the tool and in all three
  servers, as a part of what makes the suite finished ("Batches", the order).
- "the 25, 50, 75% should be run over H1C and H2C as well" (the owner, 2026-12-29).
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

In [plan/adhoc/phase-12r-details.md](adhoc/phase-12r-details.md).

## What is never claimed from one machine

In [plan/adhoc/phase-12r-details.md](adhoc/phase-12r-details.md).

## What a run takes of the computer

In [plan/adhoc/phase-12r-details.md](adhoc/phase-12r-details.md).

## While it is developed on this PC

In [plan/adhoc/phase-12r-details.md](adhoc/phase-12r-details.md).

## How a run is placed on this PC

In [plan/adhoc/phase-12r-details.md](adhoc/phase-12r-details.md).

## What the first page looks like

In [plan/adhoc/phase-12r-details.md](adhoc/phase-12r-details.md).

## How each server reaches its databases

In [plan/adhoc/phase-12r-details.md](adhoc/phase-12r-details.md).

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

The order is 1, 2, 3, 4, 7, 8, then 5, 6, 9 and 10; why, in
[plan/adhoc/phase-12r-details.md](adhoc/phase-12r-details.md). Hyper-V on every core (10)
is one of the owner's three platforms by name, so each page has its row, as "not
measured", until it is.

### 1. The load tool

*3 done: [in full](done/phase-12r-benchmark-suite.md).*

In benchmarks/suite/load: a program in C++ over `net::network`, one thread and one network
for each core. For the owner: point it at any server and read the table.

- [ ] Every server, way and call works once: `benchmarks/suite/suite_check.py`, whose
      table has the holes. On 2026-12-29 all did on Linux but what stands below.
  - [x] A table for Linux: 529 of its 570 cells worked, three were held up, and 38 were
        vtr's by HTTP/3: 35 worked later, and `browse` on two processors, on Windows too.
  - [x] TechEmpower's rows go to the two programs that were made for them.
  - [x] 20,000 connections stand and are answered, by HTTP/1.1 on all three and by HTTP/2
    on Tokio and ASP.NET Core, each on one processor.
  - [x] A table for Windows (--windows). (done: plan/done/phase-12r-benchmark-suite.md)
    - [x] vtr's shares by HTTPS all worked in the whole table of 2026-12-30.
    - [x] A server that only waits gets [more
          connections](adhoc/phase-12r-details.md#a-share-that-takes-more-connections).
      - [ ] The load tool does not see there that a server stood in line.
    - [x] The standstill of some 190 ms at Tokio's server is
          [Windows'](adhoc/phase-12r-details.md#tokio-stands-still-on-windows).
      - [ ] `suite.py` measures there at normal priority, and its page says so.
      - [ ] The load tool says there which run was hit.
      - [ ] Unexplained: a run of ASP.NET Core with an answer of 768 ms.
    - [x] The load tool no longer calls a server silent when it stood still itself.
      - [ ] That this was the one start by HTTP/3 without an answer is
            [suspected](adhoc/phase-12r-details.md#a-start-by-http3-that-nobody-answered).
    - [x] No look [stops it](adhoc/phase-12r-details.md#the-tool-stood-still) now.
      - [ ] Unexplained: a P99 over 5 ms in 5 of 30 runs; one failed `databases_test`.
    - [x] The servers call the databases at WSL's own address, since [WSL's relay stands
          still](adhoc/phase-12r-details.md#wsls-relay-stands-still).
    - [ ] The whole table takes more than its limit of ten minutes, on Linux too
          ([times](adhoc/phase-12r-details.md#open-in-the-check-of-every-cell)).
  - [ ] Columns for the shop as an image.
    - [x] Windows joins the machine on Hyper-V with the databases in
      WSL... (done: plan/done/phase-12r-benchmark-suite.md)
    - [x] suite_check.py --hyperv starts the machine, joins it, tries all but shares and 2
      processors, and... (done: plan/done/phase-12r-benchmark-suite.md)
    - [x] The image takes the joiner's connections, and rows for 2
      processors... (done: plan/done/phase-12r-benchmark-suite.md)
    - [x] The joiner is out again (the owner, 2026-12-30: "i don't want a proxy"): the
          machine calls the databases itself (`databases_test`, `shop_image_qemu`).
      - [ ] The same on Hyper-V: four runs of `many` by http1.
    - [ ] The databases have a machine of their own on Hyper-V (the owner, 2026-12-30:
          "just install them on hyper-v";
          [steps](adhoc/phase-12r-details.md#the-databases-own-machine)).
      - [x] Its disk and the way into it work in QEMU (`databases_there_test`), and on
            Hyper-V as `vtr-test` (2026-12-30).
      - [ ] The runner for two machines is read and installed.
      - [x] The contract passes there, round trips included: 30 of 30 runs (2026-12-30;
            [what was wrong](adhoc/phase-12r-details.md#the-databases-own-machine)).
    - [ ] The same on Hyper-V: on one core 176 of 177 cells work, HTTP/3 too (2026-12-29).
      - [x] 10,000 connections by h2 lose no request, 4 of 4 runs, at 16,000 to 19,000 a
            second: RAM below 4 GiB was uncached
            ([counts](adhoc/phase-12r-details.md#10000-connections-by-h2-on-hyper-v)).
    - [ ] `cached-queries` by HTTPS, the first cell of that row, had no answer to 32 calls
          in 3 s from the image under QEMU, once in one run; by HTTP/2 after it, it worked.
          Not explained.
    - [ ] `--machine` with `image.py` loses connections that come at once: QEMU's own
          network lets one wait at a port. 28 of its 142 cells failed so, most by h2c or
          with 2,000 connections. Over a cable (`beside_the_image.py`) none did of 16.
    - [ ] `tools/hyperv/` cannot bind the machine to processors, nor end one that hangs
          ([detail](adhoc/phase-12r-details.md#what-the-check-does-not-show-yet)).
  - [x] The long run, as a trial of 3 minutes (`suite_long.py --try`), with each server on
        Linux and Windows ([what it saw](adhoc/phase-12r-details.md#the-long-run-before-its-20-minutes)).
    - [ ] Its 20 minutes with each server, without `--try`.
  - [x] One command from a fresh checkout to the page: (done:
    plan/done/phase-12r-benchmark-suite.md)
    - [ ] In a fresh Ubuntu 24.04 (QEMU), from the packages to the end without a stop. At
          e5c53db2c `contract` ended it in both of two runs: a port given twice by
          `free_port`, and calls that took longer than their round trips to PostgreSQL
          allow, GET /orders 3.84 s and POST /logout 2.23 s on vtr, /updates 2.82 s on
          Tokio. The late calls did not come again in 10 repeats and 12. Suspected: the
          computer paused, since the case takes the time for the number of round trips; to
          count them would show it, or that it is wrong.
    - [ ] On a second computer, and both measuring steps at full length.
    - [x] `suite_all.py` refuses a folder of an older commit before its first step, or
          right after its build, in the step's own words (`suite_all_test`).
  - [x] suite.py takes each row of the check (suite_rows.py), and --try goes the whole way with each on... (done: plan/done/phase-12r-benchmark-suite.md)
    - [ ] `suite.py --try --windows` over all rows in one run: 18 of 20 whole, the others
          alone ([open](adhoc/phase-12r-details.md#windows-from-a-fresh-checkout)).
- [x] Placement and the stop ("What a run takes of the computer", 0285 item 12), in WSL
  and on... (done: plan/done/phase-12r-benchmark-suite.md)
  - [ ] Not tried with `wsl --shutdown`, which would end everybody's work.
- [ ] Closed loop and open loop (decision 0285 item 3), `--connections`, `--at-once`,
      `--rate`, `--seconds`, `--warm-up`, `--runs`; P50, P90, P99 and the maximum from a
      histogram of its own whose error is under 1 %; the largest and least of the runs.
  - [x] HTTP/1.1 with pipelining, on Linux, for a page that is asked for with GET:
        `benchmarks/suite/load`, a program of its own that needs no suite.
  - [x] The warm-up lasts 15 s at least and goes on, to 60, until successive seconds agree within 5 %... (done: plan/done/phase-12r-benchmark-suite.md)
  - [x] The suite's own warm-up (`warming.py`): ASP.NET Core on one processor became four
        times as fast in 100 s, and the rule above let it go after 16.
    - [ ] TechEmpower's tests get it too, each before its first row, once the suite
          measures them.
  - [x] It on Windows, as a program of its own there by all five ways. (done:
    plan/done/phase-12r-benchmark-suite.md)
    - [ ] Its half for Windows has no test that a machine runs: `suite_check.py --windows`
          is what tries it.
    - [ ] It does not know how long a server's threads stood in line for a processor, nor
          which datagrams were lost: Windows tells neither.
    - [ ] The same line on Linux, for a server on another computer. On loopback Linux
          holds without it: 28,232 ports for each address of a server, one that waits is
          given again after a second or two (`tcp_tw_reuse` 2, loopback alone), and a
          connection to somewhere else may use the same port. Tried on 2026-12-29 with 200
          ports: the 201st connection was refused, 2.5 s later there were 200 again, and
          connections ended by a reset left none waiting. To another computer a port waits
          60 s, and the tool says only afterwards that a connection could not be made.
          While they wait, a program that asks for any free port to listen on does not
          get one of them.
  - [x] The shop's mix of calls, each of its calls alone, and TechEmpower's tests, by name (--scenario)... (done: plan/done/phase-12r-benchmark-suite.md)
    - [x] The shop on Tokio has `/fortunes` and `/cached-queries` too, as ASP.NET Core's.
  - [x] HTTPS for HTTP/1.1, by TLS 1.3 (load_secure_test, and load_https_test against OpenSSL). (done: plan/done/phase-12r-benchmark-suite.md)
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
    - [x] HTTP/3 against the shop on ASP.NET Core (MsQuic) and on Tokio (quinn), by hand
          (2026-12-29): 1, 10 and 100 streams at once and a rate, no request lost or
          wrong.
    - [ ] With a token and 100 requests at once, 1 % of the shop's answers on Tokio take 1
          or 2 seconds, by HTTP/2 as by HTTP/3, and none do that the databases are not
          asked for (P99 7 to 14 ms). It is not the relays of `conformance.py`: without
          them the mix by HTTP/2, 10 at once on 32 connections, has P99 1.59 s too
          (2026-12-29). The cause is not looked into. With the relays: `load
          https://127.0.0.1:PORT/products/1 --trust=server.pem --header "Authorization:
          Bearer <of customer 1>" --http2 --at-once=100 --connections=4`, on a busy
          computer: 3,238 a second, P50 31.6 ms, P90 1.02 s, P99 2.07 s; with `--http3`
          4,930 a second, P50 30.4 ms, P90 68.2 ms, P99 1.10 s; without a token, so
          status 401, 192,491 and 123,001 a second, P99 8.91 ms by HTTP/2.
    - [ ] A script that repeats all of it.
  - [x] HTTP/2 over http2::connection in the client's role: (done: plan/done/phase-12r-benchmark-suite.md)
    - [x] The tool's instructions and processor time for a request by HTTP/3 have a bound:
          about 9,000 and 2.7 us (`load_http3_program_test`).
    - [ ] The tool's work for a request grows with the streams on a connection (11,000
          instructions at 100): the tool looks through the requests, and
          `http2::connection` through its slots. Harmless with the limit of 100.
  - [x] By TLS it offers TLS_AES_128_GCM_SHA256 and X25519 alone, since .NET cannot pin
    them on the... (done: plan/done/phase-12r-benchmark-suite.md)
  - [ ] HTTP/3 over `quic::connection` with `http3`'s frames and `qpack`: written and
        tested (`load_http3_test`, `load_http3_program_test`, `load_http3_fuzz`).
    - [x] What its first fresh reader found (2026-12-29): (done:
      plan/done/phase-12r-benchmark-suite.md)
    - [x] What its second reader found (2026-12-29): (done:
      plan/done/phase-12r-benchmark-suite.md)
      - [ ] A server that ends each connection gently and answers nothing gets one new
            connection without a pause, since one that ends and still owes answers is as a
            good server does it.
    - [ ] The tool makes one system call for each datagram: 15,285 instructions a request
          at 100 at once, against 2,846 by HTTP/1.1 (the reader, 2026-12-29). Several in
          one call (`sendmmsg` or GSO through the ring; `net::system_network`'s socket has
          neither), and more than 10 frames in a packet where they fit.
    - [ ] A connection takes the tool about 95 KB, of which `quic::connection` is 27 KB
          and its TLS session 23 KB. To be measured again when QUIC takes its memory as it
          needs it.
    - [ ] `tls-connect` offers publicly what a client of QUIC needs of its `tls::detail`:
          the check of a server's certificate that keeps why it said no
          (`remembering_authenticator`), and that reason thrown as `connect` throws it
          (`raise_error`).
  - [x] 10,000 connections and more over HTTP/1.1, for servers that hold tens of thousands... (done: plan/done/phase-12r-benchmark-suite.md)
    - [x] The same with HTTP/3: 10,000 connections at 2,000 requests a second to the shop
          on ASP.NET Core (949 MB) and on Tokio (1,052 MB), by hand (2026-12-29), on a
          busy computer. ASP.NET Core's did not take a connection 11 times, which the
          report says.
- [ ] `--server-cpu 50` finds the rate (0285 item 4). A share that cannot be reached is
      said, with what stopped it.
  - [x] For HTTP/1.1 on Linux, one share or several: (done: plan/done/phase-12r-benchmark-suite.md)
  - [x] A share that a server does not reach by its own design is a result ("full at 24.9
        % of 4 processors"). The busiest thread's share is in every table, and a share too
        small for so many requests is refused (`--server-pid` names the right process).
  - [x] The rate is the one of the share, not the first that is near: within 1.5 % for
        shares from 25 % on, for made-up servers whose share grows with the rate's 0.4th
        to 3rd power, and with a part that never ends (`load_share_test`).
  - [x] A server that computes a fifth of its time without requests: (done: plan/done/phase-12r-benchmark-suite.md)
  - [x] A server whose threads may run on other processors than it was started on (MsQuic binds its own... (done: plan/done/phase-12r-benchmark-suite.md)
  - [ ] No test sees that such a look takes four times as long: the search says so
        (`share_search::longer`, tested), and `rate_for` in `main.cpp` does it, untested.
  - [ ] Work in another process that is only a part of all goes unnoticed: a share is
        refused only under a microsecond for each request.
  - [ ] What the system computes for the server outside of its threads (0285 item 5; at
        most about 2 points on loopback, by a reader's measurement), and a container that
        may use less than its processors, which has to be said with `--server-processors`.
  - [ ] `load_machine_share_test` can fail on a busy computer (3 times, then 0 of 12, with
        `nice`, 2026-12-30, load 6 to 37). `load_no_share_test` failed 6 of 12, then 0 of
        12. `load_server_cpu_test` takes 53 s of its 60 and ran out once.
- [x] It says when it is the limit itself (0285 item 6): threads busy for over 70 % of the
      time, a delay of its own over half of a P50, P90 or P99 (`<`), or a wait for a
      processor that another program had.
  - [ ] That the server stood in line for a processor is told by the part of the time that
        it wanted one. For a server that computes a few microseconds for a request of
        milliseconds that part can be large, and its times hardly longer.
- [x] With a rate all threads take from one line of due requests, so a request waits only
      while no connection is free, and the number of threads changes no time.
  - [ ] A connection that is just being made again counts as a free one, so a request can
        wait for it while another connection is open and idle.
- [ ] How much of the times of many connections is the tool's: without a rate, against a
      server with a delay of 1 ms, P50 is 1.13 ms with 8 connections and 1.66 ms with 64,
      or 1.35 ms with two threads of the tool, and the report blames nobody (2026-12-29, a
      busy computer). A quiet one decides. Until then the baseline gives the tool as many
      threads as keep its own delay out of the numbers.
- [ ] Its judges, for HTTP/1.1: a server on plain sockets with a set delay
      (`load_program_test`), and a simulated network with exact times
      (`load_worker_test`), a server that stands still for a second among them, which the
      closed loop hides and the open one shows.
  - [x] The law of a closed loop (connections = requests a second x time of each), and
        `wrk` on a quiet computer: a reader's figures agree with both
        (`benchmarks/suite/load/README.md`).
- [x] A result as a file (load --result, load_result_test), and benchmarks/suite/compare.py for... (done: plan/done/phase-12r-benchmark-suite.md)
  - [ ] How much the starts of one server differ on a quiet computer: it decides how many
        the baseline takes. 2 % need ten of each for a difference of 5 %, 3 % seventeen;
        the main line, the requests a second of `browse`, seven and twelve. Twelve of
        Tokio on a quiet PC differed by 0.62 % (memory by 11 %). ASP.NET Core's are to be
        measured.
  - [x] In a result, the versions and processors of the databases (load_result_test).
  - [x] Who was full: (done: plan/done/phase-12r-benchmark-suite.md)
  - [x] A long run has its course, says what rose all through it and how small a rise would not show... (done: plan/done/phase-12r-benchmark-suite.md)
    - [ ] Its 20 minutes of each server on a quiet computer. Then the hour.
  - [ ] A server that answers products from its memory passes (`load/shop.cpp`, `stock`):
        try PostgreSQL's count of reads of `products` against those that were answered.
  - [x] Three servers take turns as A B C, C B A (`suite_test`).
  - [x] The page compares times at one rate that each server holds, and not at the same
        share of their processors, where the rates differ (0285 item 4; `suite_test`).

### 2. The contract, the database and the first two servers

*4 done: [in full](done/phase-12r-benchmark-suite.md).*

- [x] A server that was not built from the sources that are there is refused (built.py):
  (done: plan/done/phase-12r-benchmark-suite.md)
  - [x] The baseline command asks it before it starts a server. It runs `conformance.py`
        first, and has a fresh database for each start.
  - [ ] What TechEmpower's `/updates` wrote is counted after a run, as the shop's orders
    are.
- [ ] Tokio's compiler is the nightly 1.96 on Windows and 1.101 on Linux: the page says
      so, or the owner is asked for one version before the two systems are compared.
- [ ] The server on ASP.NET Core, for Windows and Linux.
  - [x] On Linux: passes the conformance test over HTTP/1.1, HTTPS, HTTP/2 without TLS and with it, and... (done: plan/done/phase-12r-benchmark-suite.md)
  - [x] On Windows: passes both parts of the conformance test over all five ways, HTTP/3
    with the MsQuic... (done: plan/done/phase-12r-benchmark-suite.md)
  - [ ] On Windows its key is in a file of the user's profile
        (`%APPDATA%\Microsoft\Crypto\Keys`) while it runs, since Windows' TLS takes none
        that is only in memory. `beside.exe` removes what a killed one left; whatever
        starts the server for load does so too.
  - [ ] Not checked on Windows: that nothing else is written into the user's profile.
  - [ ] Its counters have no number of open connections, nor of requests that waited for a
        connection to memcached: neither client tells it.
- [ ] The server on Tokio, for Windows and Linux.
  - [x] On Linux: passes the conformance test over HTTP/1.1, HTTPS, HTTP/2 without TLS and
        with it, and HTTP/3 (2026-12-28), with the round trips to PostgreSQL that the
        contract allows.
  - [x] On Windows: passes the same as on Linux (2026-12-29), built by the nightly that is
        there.
  - [ ] That is 1.96, and Linux has 1.101: the page says so, or the owner is asked for the
        same version before the two are compared.
  - [ ] No test sees that all UDP sockets are open before the first request (tried by
    hand).
- [ ] Faults of the cases on Windows
  ([numbers](adhoc/phase-12r-details.md#open-in-the-two-servers)):
  - [x] a call beside the password hashes waited in our own `beside.py`;
  - [ ] ASP.NET Core failed that case once after its repair: not explained;
  - [x] a wrong password took more work: .NET compiled beside it;
  - [x] a run without a verdict leaves its output (`conformance_output_test`).
- [x] Each of the two read once by somebody who has not written it (2026-12-28), with the questions... (done: plan/done/phase-12r-benchmark-suite.md)
  - [ ] The load tool's side of the last: whoever starts ASP.NET Core's server for a run
        calls `processors.py` with its number once it listens and again after the first
        requests over HTTP/3, and a thread outside ends the run.
- [ ] The number of connections of each found ("How each server reaches its databases"),
      and the three counts of it on the page.
  - [x] The search for the settings of each: `benchmarks/suite/connections.py` tries them
        by one rule for each server, over TechEmpower's calls too
        ([details](adhoc/phase-12r-details.md#how-each-server-reaches-its-databases)).
    - [ ] The rule's 3 % are chosen: see on the first quiet run how much equal starts differ.
    - [ ] The search itself on a quiet computer, before any number of TechEmpower's rows.
  - [ ] The shops' goes by `browse` alone. For Tokio also `--lent` for each mix: with
        orders alone ASP.NET Core uses all 100, and Tokio's server a quarter or half.
  - [x] Tokio's sign-ins and sign-outs are written on the lent connections, since their
        commits held up the reads that shared one with them (a reader's finding,
        2026-12-29; not measured against the other way).
  - [x] A client that leaves Tokio's server while it writes holds up nobody
        ([details](adhoc/phase-12r-details.md#open-in-the-two-servers)).
    - [ ] At the other two, who left before its turn takes it.
- [ ] The page of these two, on Linux and on Windows, by TLS and in plain HTTP, with 5 %
      of sessions that memcached does not have, and the share that it measured.
  - [ ] A call without a token beside `/me`, which shows what
        [Enyim](adhoc/phase-12r-details.md#what-the-page-says-of-the-two-servers) costs.
  - [ ] It says what holds each of the two back
        ([the list](adhoc/phase-12r-details.md#what-the-page-says-of-the-two-servers)).
- [ ] The second mix, `browse-login`, with a login in every 1,000 requests: what a
      password hash of 20 ms does to the answers beside it.

### 3. The two clients, as far as the shop needs them

- [ ] libraries/net/postgres (0285 item 7), which is there but for the open lines below.
  - [x] The protocol with its fuzz target, and the database with a pool for each core
        (`postgres_random_test`).
  - [x] A real PostgreSQL, killed and started under 60 callers (`postgres_outage_test`).
  - [x] `when_all` over a list of tasks (`coro_when_all_range_test`), and
        `postgres::batch`: `/queries`' 500 rows with one wait (`postgres_batch_test`).
  - [x] [First use](adhoc/phase-12r-details.md#a-statements-first-use) in two round trips.
  - [ ] A long batch that nobody waits for, on a server without a cancel key
        ([details](adhoc/phase-12r-details.md#an-open-case-of-a-batch)).
  - [ ] A real pgbouncer in between, in its transaction and its statement mode. It is not
        installed here; a made-up server tests the names.
- [x] libraries/net/memcached (0285 item 8) with get, fill, find and remove over one connection for... (done: plan/done/phase-12r-benchmark-suite.md)
  - [ ] Later: whoever asks while another fills waits for it a short time, bounded by
        `within`. A price that everybody asks for ends for all at one moment, and today
        all of them go to the database.

### 4. The shop on vtr, on one core

*2 done: [in full](done/phase-12r-benchmark-suite.md).*

- [ ] benchmarks/suite/servers/vtr, one source for Linux and Windows over HTTP/1.1,
      plain and with TLS, passes the conformance test. Its twin runs in ctest with a
      database and a cache that are made up.
  - [x] On every core of Linux, its counters too (`shop_test`; ThreadSanitizer on 8).
    - [x] The same with ThreadSanitizer for `/cached-queries`, whose rows all cores share:
          no report, and 209 without the guard (2026-12-29, by hand).
    - [ ] The same over HTTP/2.
  - [x] On Linux and on Windows both parts of `conformance.py`, all five ways, on one
        processor and on three (2026-12-29).
- [ ] What `web` and `web-server` lack for it is built.
  - [ ] Where vtr needs more lines than the other two: the list is in
        `benchmarks/suite/servers/vtr/README.md`.
  - [x] An API's refusals in one form of its own (`answer_refusal`,
        `web_server_refusals_test`), also what the server refuses before a handler.
  - [x] A certificate that an authority signed, from its two files
        (`web_server_given_test`).
    - [ ] Root's key that the server's group may read is refused, as are a container's
          secrets ([the rule](adhoc/phase-12r-details.md#which-key-files-a-server-takes)).
    - [ ] A renewed certificate without a restart of the server.
    - [ ] The two files on Windows: tried with a made-up network only.
  - [x] One address of the machine and a port (`web::at`, `web_server_at_test`).
  - [x] How many statements wait behind others (`database_stats::behind`,
        `postgres_care_test`).
  - [x] Over HTTP/2 what the server refuses itself has a body (`http2_refusal_test`).
    - [ ] Over HTTP/3 it has none.
  - [x] A server given by its address needs no resolver (`network_test`).
    - [ ] `tls-connect` (`reach`) and `web-client` (`reach_by_own_names`) still make one.

### 5. Hyper-V without an operating system, on one core

- [ ] The shop as an image, against the database, beside the two other platforms' numbers
      of Windows. A call to `--end-at` ends it.
  - [x] The image speaks HTTP/1.1, HTTP/2 and HTTP/3 on one core: `conformance.py` passes
        over all five ways on KVM, through `beside_the_image.py`.
  - [x] The same image on every core of its machine, over all five ways: `conformance.py`
        passes with 4 cores on KVM (HTTP/3: `web_server_machine_h3_test`).
    - [ ] It has not run over HTTP/3 on several cores of a real Hyper-V.
  - [x] `shop_image_qemu` starts the image: the address line, the way to a database, and
        the end by a call, on 1 core and on 4.
    - [ ] Its wait of 60 s without an address has no test there.
  - [x] busy_ns of /counters has each core's busy time (net::watched_board), and load takes a machine's... (done: plan/done/phase-12r-benchmark-suite.md)
    - [ ] Its shares on Hyper-V, of 4 and 8 cores with [more
          threads](adhoc/phase-12r-details.md#more-threads-for-a-machine) of the tool.
  - [ ] Unexplained: [a SYN](adhoc/phase-12r-details.md#a-syn-that-was-sent-again), [a
        second](adhoc/phase-12r-details.md#a-second-without-calls-on-4-cores).
  - [ ] That `conformance.py` sees when a machine listens has no test but its own runs.

### 6. A profile in one command

- [ ] `benchmarks/suite/suite_trace.py vtr --windows --rate 50%` starts everything, brings
      the load to its rate, collects for ten seconds, and leaves the profile and the
      result side by side, for each of the three servers (`test_suite_trace.py`,
      `test_perf_watch.py`).
  - [x] Windows: uProf's functions of the running server, and its counters by the runner
        that is installed.
    - [ ] uProf's timer saw 0.4 to 0.8 s of 0.6 to 1.3 s of the servers' own code, and why
          is not known. The page takes the seconds from Windows and only the shares from
          uProf, so a function that it misses more often than others would look too small.
    - [ ] ASP.NET Core is refused there: uProf has no names for what .NET compiles while
          it runs. On Linux they are there.
  - [x] Linux without an install, WSL too: the kernel's own samples
        (`tools/perf/sampling.py`), of the program's code; the kernel's part is one line.
  - [ ] VTune: `--with vtune` attaches to the server by `vtune.watch()`. It was run over a
        stand-in alone (`test_perf_watch.py`): the first run on the Linux lead's machine
        tells whether VTune takes these options with `-target-pid`.
  - [ ] An image without an operating system: each core's busy share and vtr's own
        counters.

### 7. Every core on Linux and Windows

- [ ] The function beside `net::run`, and what is below it in the table (decision 0289).
  - [x] On Linux: `net::run_on_every_core`, `net::one_each`, `net.core().share_of(n)`,
        `sync::guarded` (`network_testing_cores_test`, `net_linux_cores_test`).
  - [x] The network says what the processor has for AES-GCM, net.crypto_features(): (done:
    plan/done/phase-12r-benchmark-suite.md)
    - [x] tls-connect, for web-client and dns-over-tls, asks it for each connection,
      and... (done: plan/done/phase-12r-benchmark-suite.md)
      - [ ] One test that sees both: a request by `web::client` over a real network runs
            AES by the processor. Now one sees that the network is asked, and another
            that the ciphers get its answer.
    - [ ] The board of a PC (`examples/fridge/pc_board.hpp`) has the driver's own card, so
          its machine does not say it. No program on it has TLS.
  - [x] web::serve on it, with HTTP/1.1 and HTTPS, on Linux: (done: plan/done/phase-12r-benchmark-suite.md)
    - [ ] One server after another at the same port in one run ([the case and a
          proposal](adhoc/phase-12r-details.md#one-server-after-another-at-one-port)).
    - [ ] The name of `web::found_as` is lost when [its core alone
          ends](adhoc/phase-12r-details.md#when-one-core-alone-ends-its-server).
    - [ ] A port that is closed keeps its memory until the run ends, about 54 KiB for each
          time that all cores close and open it again (85 MiB after 1,500).
    - [ ] [What was not tried](adhoc/phase-12r-details.md#not-tried-on-every-core): four
          things on Linux, and four on Windows.
    - [x] Its numbers on up to 4 processors, on a quiet machine: 3.91 times as many
          answers on four, for a page that computes (`web-server`'s README).
      - [ ] A page that costs its handler nothing was answered 2.44 times as often on two
            processors as on one. More than twice is not explained. First suspects, for
            the next quiet window: the warm-up, or a load tool on the server's first
            processor.
      - [ ] More than 4 processors (the owner's word), and Windows.
    - [x] A thread is not bound to its processor: bound ones were as fast (decision 0289,
          item 13 and the numbers in its Evidence).
  - [x] Windows: net::run_on_every_core there, with one accepting thread by the same code as on Linux... (done: plan/done/phase-12r-benchmark-suite.md)
    - [ ] Its numbers, in the quiet run: what a new connection costs the accepting thread.
          It calls Windows four times for each: the accept, two for what the socket has of
          its listener, and one that finds nobody.
  - [ ] A signal between cores, for event streams: what one learns reaches another's pages.
- [ ] The quiet run, with the owner's word for more than 8 cores: the three questions that
      decision 0289 lists as open. [Which processors, and how many
      minutes](adhoc/phase-12r-details.md#who-gets-which-processors).
- [ ] While developing: the server on 2 threads, the tool and the databases on 1 each,
      `GET /me` alone.
- [ ] The page of 1, 2, 4, 8 and 16 threads for each server, and how evenly vtr's threads
      were busy: connections are divided evenly, the work that they ask for is not.

### 8. HTTP/2 and HTTP/3

- [ ] `web::h2` and `web::h3` for `web::serve`, on every core, and the shop with both; the
      other two servers have both.
  - [x] `web::h2`: over https, and without it for a client that begins with HTTP/2's own
        words, on every core (decision 0289 items 23 to 26; `web_server_h2_test`).
    - [ ] A quiet connection of HTTP/2 holds some 110 KiB, so 10,000 of them a gigabyte.
          `http2`'s storage on demand is work that has begun elsewhere (phase 16, R1). It
          opens the connection's loop: one function for its next deadline then.
    - [ ] Its numbers, on a quiet machine, and of how many connections at once.
  - [ ] `web::h3`: a socket for each core at one port.
    - [x] On one core and on every core, the shop too (decision 0289 items 27 to 29,
          35 to 39).
    - [ ] One Windows start in 100 failed, unexplained; a client that moves connects
          again; [both](adhoc/phase-12r-details.md#what-is-open-of-http3-on-every-core).
    - [ ] A fuzz target of `quic` for the endpoint: arrivals, closes, time and refused
          memory, over `consistent()`. With the next change of the endpoint.
    - [ ] A quiet one holds some 110 KiB; four smaller things
          ([list](adhoc/phase-12r-details.md#what-is-open-of-http3-on-one-core)).
    - [ ] `http3`: the program's words for a 431, for a 408, for a 413 of a body that is
          given whole and for a 503 without memory for either, as over HTTP/1.1 and
          HTTP/2.
- [ ] The three versions on one page for each server.

### 9. The rest of the two clients

In [plan/phase-12d-application-libraries.md](phase-12d-application-libraries.md).

### 10. Hyper-V on every core

*1 done: [in full](done/phase-12r-benchmark-suite.md).*

### Later, by itself

- [ ] The functions in which an image spends its time: the timer's interrupt notes where
      each core was, read over HTTP and named by `symbolize.py`; linked only when asked
      for. When a profile of an image is wanted that Windows and Linux cannot give.

## For the owner alone

*3 done: [in full](done/phase-12r-benchmark-suite.md).*

- [ ] Whether there is a second computer for the tool and the database. Without one,
      nothing can be said about a server that has a whole machine.
- [ ] When a page is wanted as a result (first after batch 2): a time at which the suite
      may have the whole PC for some minutes. The owner can start it, or say yes to an
      agent's run.
- [ ] For batch 10: the installed runner gives a VM 8 processors at most.
