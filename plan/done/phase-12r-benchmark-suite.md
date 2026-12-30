# Phase 12r: The benchmark suite (M6): what is done

Moved word for word from [the open file](../phase-12r-benchmark-suite.md).

## 1. The load tool

- Under "Closed loop and open loop (decision 0285 item 3), --connections, --at-once, --rate, --seconds, --warm-up, --runs; P50, P90, P99 and the maximum from a histogram of its own whose error is under 1 %; the largest and least of the runs":
  - [x] The warm-up lasts 15 s at least and goes on, to 60, until successive seconds agree
        within 5 % (or as well as they do by chance), by the same rule for all servers;
        the report says how long it took and whether the server became steady
        (`load_histogram_test`, `load_program_test`). It is one for all runs and shares,
        and no server is started again between them.
  - [x] HTTPS for HTTP/1.1, by TLS 1.3 (`load_secure_test`, and `load_https_test` against
        OpenSSL). The server's certificate is checked: by the system's authorities, or by
        what `--trust` names, and a refusal says what to type. The report names the
        protocol, and how many handshakes fell into the measured time.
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
  - [x] 10,000 connections and more over HTTP/1.1, for servers that hold tens of thousands
        (`plan/rules.md`, "Between embedded and general purpose"). Measured with 10,000,
        and with 40,000 on two addresses (`--addresses`): the times of 64, and about 4 KB
        each (`benchmarks/suite/load/README.md`, `load_program_test`). All are gone
        through before the first request is due and after the last, at no time between.
    - [x] The same with https: 10,000 connections to Kestrel at 2,000 requests a second,
          225 MB, so about 20 KB each (measured by hand, 2026-12-28, with portable AES in
          the tool).
    - [x] The same with HTTP/2: 10,000 connections to the shop on Tokio at 2,000 requests
          a second, 292 MB by TLS and 106 MB without (by hand, 2026-12-28; by TLS with
          portable AES in the tool). The tool's own
          part of the times was large (P99 4.6 ms without TLS), on a computer that other
          programs used as well.
- [x] Every answer's status, length and content is checked against the first answer. Wrong
      answers and lost requests are counted apart, and are no requests done.
- Under "--server-cpu 50 finds the rate (0285 item 4)":
  - [x] For HTTP/1.1 on Linux, one share or several: the listening program is found by its
        socket, and its share is what it and its children computed over the processors
        that it was given: those that it may run on, or `--server-processors`
        (`load_share_test`, `load_server_cpu_test`).
  - [x] A server that computes a fifth of its time without requests: at 25 %, with looks
        up to a point off, 19 of 20 searches end within a tenth of the true rate. It is
        looked at for longer, and the report says how much of the rate a point is
        (`load_share_test`).
  - [x] A server whose threads may run on other processors than it was started on (MsQuic
        binds its own to all of the computer) gets no share: both numbers are told, with
        `--server-processors` as the way out. Looked at again after each run, since such
        threads can come with the load (`load_share_test`, `load_server_cpu_test`). With
        MsQuic itself it is to be seen with HTTP/3.
- [x] Requests that a server drops after an idle time are counted as dropped when they are
      more than one in a hundred of those (`load_worker_test`); fewer are told apart, and
      never called ordinary.
- [x] The summary of several shares has the processors, the share asked for beside the
      reached one, what is wrong with each row, and a row for one that was not reached.
- Under "Closed loop and open loop (decision 0285 item 3), --connections, --at-once, --rate, --seconds, --warm-up, --runs; P50, P90, P99 and the maximum from a histogram of its own whose error is under 1 %; the largest and least of the runs":
  - [x] By TLS it offers `TLS_AES_128_GCM_SHA256` and X25519 alone, since .NET cannot pin
        them on the server's side everywhere; the report names them, and
        `benchmarks/suite/contract.md` has the line (`load_https_test`, `tls::over`).
    - [x] The same for QUIC, with HTTP/3 (`load_http3_program_test`).
- Under "HTTP/3 over quic::connection with http3's frames and qpack":
  - [x] What its first fresh reader found (2026-12-29): a stranger's datagram ended a
        connection; the wait for a stream was in no time; the report blamed the wrong
        side for a broken rule, for datagrams that the tool lost and for its own lack
        of places; a random error number had a name (`load_http3_faults_test`). The
        first three for HTTP/1.1 and HTTP/2 too, where they have them.
  - [x] What its second reader found (2026-12-29): the tool's own delay was told with
        `--rate` alone; one request that was refused 4,200 times counted as so many, and
        went round without a pause; a server that refuses all, or answers against the
        rules alone, was said to take no connection. The datagrams that the server's
        sockets lost are told of its side, on Linux (`load_http3_faults_test`,
        `load_http3_program_test`).
- Under "Closed loop and open loop (decision 0285 item 3), --connections, --at-once, --rate, --seconds, --warm-up, --runs; P50, P90, P99 and the maximum from a histogram of its own whose error is under 1 %; the largest and least of the runs":
  - [x] The shop's mix of calls, each of its calls alone, and TechEmpower's tests, by name
        (`--scenario`), each answer compared with the right one. An order is never sent
        behind another request of HTTP/1.1, nor another behind it (RFC 9112 9.3.2), and
        the report says so when `--at-once` is over 1 (`load_mix_test`,
        `load_scenario_program_test`). By hand against both servers (2026-12-29): every
        call of the shop, and the mix by all three protocols.
    - [x] The mix weighs the same for a fast server and a slow one, a session that no
          cache has is used once whoever forgets what, and a server that keeps nothing
          fails: the database is asked after each run (`load_kept_work_test`,
          `load_scenario_program_test`). A long run has more such sessions
          (`database.py --sessions`).
    - [x] The new orders have the totals of their lines, the products' prices and the
          customers who sent them (their numbers, added up), and memcached was asked for
          each session (`load_kept_work_test`). What was answered is on the disk
          (`conformance.py`; `synchronous_commit` turned off fails it on both servers).
- [x] A result as a file (`load --result`, `load_result_test`), and
      `benchmarks/suite/compare.py` for several of each server (`compare_test`): it names
      a difference only between five starts or more of each, measured in turns with a
      fresh database each, and about two equal servers on 1 page of 100 at most.
- Under "A result as a file (load --result, load_result_test), and benchmarks/suite/compare.py for":
  - [x] Who was full: numbers that the databases or the tool set are named as that, with
        the server's idle part, and get no verdict. Of 8 processors, 2 for the server, 2
        for the tool and 4 for the databases leave the server as the limit; with 4, 2 and
        2 the databases were (Tokio, `browse`, 2026-12-29).
- Under "A result as a file (load --result, load_result_test), and benchmarks/suite/compare.py for":
  - [x] A long run has its course, says what rose all through it and how small a rise would
        not show (load_trend_test, load_course_test, load_long_run_test).
    - [x] `suite_long.py` runs each server so, and one with a doubt a second time
          (`suite_long_test`): one run in ten of a steady server looks slower.
- Under "Closed loop and open loop (decision 0285 item 3), --connections, --at-once, --rate, --seconds, --warm-up, --runs; P50, P90, P99 and the maximum from a histogram of its own whose error is under 1 %; the largest and least of the runs":
  - [x] It on Windows, as a program of its own there by all five ways. The databases stay in
        WSL, where `looks.py` tells it what they compute.
    - [x] It leaves the computer its outgoing ports. Windows has 16,384, and one that was
          closed first on this side waits two minutes. The tool counts what is free before
          a load and ends its connections by a reset; the check has one load of a thousand
          connections or more at a time.
- Under "Every server, way and call works once":
  - [x] A table for Windows (`--windows`). On 2026-12-29 531 of its 570 cells worked: all
        of Tokio and ASP.NET Core, and of vtr all but HTTP/3 and the search for a share by
        HTTPS.
        `conformance.py` passes for vtr's shop there by the four ways that it speaks.
- Under "Columns for the shop as an image":
  - [x] `suite_check.py --hyperv` starts the machine, joins it, tries all but shares and
        2 processors, and tells it to end (`on_hyperv_test.py`, with a runner that is
        made up). `--machine COMMAND` does it with a machine in WSL: with
        `made_up_machine.py` 47 of 48 cells of eleven rows worked in two runs. The one
        that failed was a fault of `looks.py`, which a PostgreSQL process that was just
        ending stopped; with that repaired it worked.
  - [x] Windows joins the machine on Hyper-V with the databases in WSL:
        `beside.exe join` calls both, and two secrets come before a database is called
        (`join_test.py`, against a machine that is made up).
  - [x] The image takes the joiner's connections (`--parked`, `joined_network_test`),
        and the whole way works with it under KVM: the load tool and `beside.exe` on
        Windows.
  - [x] The rows for 2 processors: a machine of as many cores, the joiner at a port of each
        (`join_test.py`). They work on Hyper-V too, by all but HTTP/3 (2026-12-29).
  - [x] The joiner asked memcached over a connection for each way (`each_way_test`), since
        [WSL's relay stands
        still](../adhoc/phase-12r-details.md#wsls-relay-stands-still).
  - The joiner, its tests, `each_way.py`, `--parked` and `made_up_machine.py` were taken
    out on 2026-12-30, by the owner's word of that day: "i don't want a proxy. don't do
    that." The machine calls the databases itself.
- Under "Every server, way and call works once":
  - [x] `suite.py` takes each row of the check (`suite_rows.py`), and `--try` goes the
        whole way with each on Linux.
    - [x] ASP.NET Core with 20,000 connections by HTTP/1.1 asks memcached for its sessions
          ([cause](../adhoc/phase-12r-details.md#open-in-the-check-of-every-cell)).
- Under "Every server, way and call works once":
  - [x] One command from a fresh checkout to the page: `suite_all.py`
        ([the page for the Linux computer](../briefs/linux-baseline.md)).
    - [x] In a fresh Ubuntu 24.04 under QEMU, by the page alone, with Ubuntu's .NET SDK:
          each step with `--try` at b489a35f5 (2026-12-30).
- [x] Placement and the stop ("What a run takes of the computer", 0285 item 12), in WSL
      and on Windows, each cell tried by `suite_ends.py`, those of Linux in ctest too
      ([cells](../adhoc/phase-12r-details.md#how-every-program-is-to-end-with-the-suite)):
  - [x] started from a shell that is bound to some threads, nothing runs on others, and on
        Windows on no more than as many;
  - [x] server, tool and databases are on threads of their own; with fewer than four cores
        the suite refuses, and for Windows the page says where the databases are; what
        will be used is printed first;
  - [x] after Ctrl+C, `kill -9`, a closed terminal, a crash of server or tool, and the end
        of the run, no program that it started is left on either side.

## 2. The contract, the database and the first two servers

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
- Under "The server on ASP.NET Core, for Windows and Linux":
  - [x] On Linux: passes the conformance test over HTTP/1.1, HTTPS, HTTP/2 without TLS and
        with it, and HTTP/3 with MsQuic (2026-12-28), with the round trips to PostgreSQL that
        the contract allows. `servers/build.py` builds it with the SDK of Windows, so WSL
        needs no SDK.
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
- [x] A server that was not built from the sources that are there is refused (`built.py`):
      a mutation run leaves one with a planted fault behind.
  - [x] The load tool asks it too, once it has found the server's process, and refuses a
        server that was built again since it started (`load_built_test`).
- Under "The server on ASP.NET Core, for Windows and Linux":
  - [x] On Windows: passes both parts of the conformance test over all five ways, HTTP/3
        with the MsQuic that .NET brings (2026-12-29). A program in WSL does not reach
        127.0.0.1 of Windows, so `beside.py` and `servers/beside/` carry the connections
        over standard input and output, for answers and never for load. They hold the
        server on the processors that it was given by a job object, which MsQuic's threads
        leave otherwise.
- [x] A server that is started on Windows for load runs in a job object with a limit on
      its processors, not under a mask alone: 40 threads of MsQuic left the mask.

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

## 7. Every core on Linux and Windows

- Under "The function beside net::run, and what is below it in the table (decision 0289)":
  - [x] The network says what the processor has for AES-GCM, `net.crypto_features()`: Linux,
        Windows, `net::machine` with the cards of Hyper-V and of the desk; the made-up
        network has none until the test says so (`net_linux_test`, `hyperv_board_test`).
    - [x] `web::serve` with `web::https` asks it, with a line at the start where a network
          has no answer (`web_server_system_test`).
- Under "The network says what the processor has for AES-GCM, net.crypto_features":
  - [x] `tls-connect`, for `web-client` and `dns-over-tls`, asks it for each connection,
        and `connect_options::cpu` is gone. Of `web::client` by https (2026-12-29,
        linux-clang, user space): a request for 300 bytes on a kept connection 386,400
        instructions before and 31,400 after; one for 1 MiB 549 and 5.1 million; the
        first with its handshake 12.9 and 11.6 million (`tls_connect_test`,
        `web_client_made_up_test`, `dns_over_tls_test`).
- Under "The function beside net::run, and what is below it in the table (decision 0289)":
  - [x] `web::serve` on it, with HTTP/1.1 and HTTPS, on Linux: one server to its clients and
        to the person at the console (`web_server_cores_test`, `web_server_threads_test`,
        `web_server_descriptors_test`).
    - [x] A fresh reader for the hand-over between cores and for the server on it
          (2026-12-29). What it found is repaired: a request's arena in a `sync::guarded`
          was a race; a program that ended its server ended one core's in silence; a
          global object was refused with a false reason; `web::tells` ran on two threads
          for two ports; three mutants lived; a struct with bit-fields did not compile in
          a guard (`web_server_cores_test`, `web_server_together_test`,
          `network_testing_cores_refused_0`, `_15` to `_18`).
- Under "The function beside net::run, and what is below it in the table (decision 0289)":
  - [x] Windows: `net::run_on_every_core` there, with one accepting thread by the same code
        as on Linux, and `web::serve` with HTTP/1.1 and https on it (2026-12-29).
    - [x] `iocp_quic_test`, "a QUIC server that has refusals reported", failed in 9 of 36
          runs with 88 to 96 of the 100 refusals that it counts. Windows reports 100 in
          each half second, for all programs together, and the case before had used 12. It
          asks for 60 now and passed 12 of 12. No receive is lost to a cancel that meets
          it (`iocp_cancel_race_test`).

## 3. The two clients, as far as the shop needs them

- [x] libraries/net/memcached (0285 item 8) with `get`, `fill`, `find` and `remove` over
      one connection for each core, and its fuzz target. What was removed does not come
      back, in every order of a few steps (`memcached_orders_test`), under faults by
      chance (`memcached_random_test`) and with a real memcached that is stopped, killed
      and started again (`memcached_peer_test`); decision 0288 says how.

## 4. The shop on vtr, on one core

- [x] vtr's server was read by somebody who has not written it: nothing on the wire is
      left out, and what is slow is phase 16's item 13. `conformance.py` found neither a
      server that remembers a right password nor one that keeps products; now it does.
- [x] One command measures the three servers and makes the page above.

## 10. Hyper-V on every core

- [x] On every core with one channel, its core handing frames to their owners (0289, items
      30 to 34; `ferry_qemu`, `hyperv_board_cores_test`).
  - [x] `ferry_hyperv_uefi` on a real Hyper-V (2026-12-29): every core answers, with 4
        processors (46, 46, 57 and 51 of 200 visitors over HTTP; 60, 44, 51 and 45 over
        HTTPS) and with 8, and each seat is sold once. What no server of the suite needs is
        in phase 13g, "Every core of an image, beyond the benchmark".

## 5. Hyper-V without an operating system, on one core

- Under "The shop as an image, against the database, beside the two other platforms' numbers of Windows":
  - [x] `busy_ns` of `/counters` has each core's busy time (`net::watched_board`), and
        `load` takes a machine's share from it. A run that its two answers do not cover has
        no share and says why (`load_machine_share_test`).
    - [x] [Its shares](../adhoc/phase-12r-details.md#the-shares-of-an-image-on-kvm): all three
          on 1 core of KVM; on 4, 25 % alone, since core 0 is full at a third of all.
