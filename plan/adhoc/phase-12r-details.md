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

## When one core alone ends its server

The name of `web::found_as` goes with the core that has it when that core alone ends its
server; a line says so. Another core could take it, and until then the page for a foreign
name could lead to an address.

## What is open of HTTP/3 on one core

The first is the author's count of 2026-12-29 (sizes of GCC); a reader found the others on
the same day.

- A quiet connection holds a place of some 110 KiB, so 10,000 of them 1.1 GB. Nearly all
  of it is the slots of 107 streams (688 bytes each) and the records of sent packets (280
  bytes each), of which a quiet one uses a few. Proposal: some 12 slots and 16 records in
  the connection, and a block with all of them from a pool while it needs more. It must
  cost hello_web nothing.
- The shop's image, 10,000 connections at once over HTTP/3 (`/plaintext`, 12 s, one run
  each, KVM, a computer in use, 2026-12-30). With 4,096 MB all are served: on 4 cores the
  pages in use rose to 1,750 MiB (179 KiB for each connection) and P99 was 8.0 s, on 1
  core 1,596 MiB (163 KiB) and 11.2 s. With 1,024 MB on 4 cores two runs served 4,649 and
  4,018 of them, the others never had an answer, and up to 45 % of the requests ended
  without a whole one.
- What a crowd held stays with the server while nobody comes: after the refusals 649 MiB a
  minute later, after the 10,000 that were served 1,331 and 1,367 MiB. New clients bring
  it back: 255 MiB when 3,000 came after the refused crowd, who were all served, as 3,000
  were before it. Meanwhile TCP and the program cannot have it.
- A request that is half sent at the end holds the server up for its 5.6 s, and no line
  says so.
- The key of the stateless resets is not wiped at the end.
- Behind a port mapping `Alt-Svc` names the inner port.
- When crowds of 700 come and go, the free places are given back and taken again with each
  (704, 192, 704). A reader measured no time lost by it.

## What is open of HTTP/3 on every core

- On Windows the suite once gave up on the shop after 30 s, whose log said that it served
  at all its ports. Seen once in 100 starts (2026-12-29); 92 of them one after another, 80
  with busy processors, took under 1.5 s each. A port that another program had in WSL gave
  the same picture when it was planted: `beside.py` took its ports there late, and lost
  the failure in a thread. It takes them first now and names the one that is taken;
  whether that was the cause is not proven. The next time the message says what was asked
  and what `beside.exe` had found.
- A new client waits behind a core that computes.
- A client whose address changes connects again: the next section.
- For each frame that core 0 sends for the others, `core_card::let_out` looks at the rings
  of all cores. The work grows as the square of their number: fine at 8, to be measured
  before a machine has many more.

## A client that moves between cores

A proposal (2026-12-30) for Linux, Windows and a machine without an operating system, read
out of the code; nothing of it is built or measured. For after the first baseline, if its
counts for each core ask for it. On main no connection ID names a core, and clients are
asked not to move on several cores (decision 0289 item 38). The branch `http3-cores`
(8986557ff) has names of connections that say their core, and a ring between the cores.
Before it is taken: +0 bytes in hello_web, and a reader. The rest of this section is
written for the machine without an operating system.

What a reader of it found, to be answered first:

- A client's Initial that carries the server's ID, after its router gave it a new port,
  starts a second connection on another core and holds a place there (RFC 9000 9;
  `quic/src/endpoint.cpp`).
- Datagrams that are handed on could crowd TCP out of the one inbox of 256 frames. They
  need a share of it and a count.
- Each of them costs two copies, a second way through the stack and a turn of the wrong
  core's driver.
- The client's own stateless reset lands on the wrong core. The reset token is to be
  checked before the core's name.
- The branch's `core_endpoint` is a better start than `core_names` alone.

Core 0 goes on dividing UDP by the hash of both addresses and ports (`net::steer`), and
reads nothing of QUIC. Each core has a socket at the port. The core that the hash names
reads the ID, and only when it does not know it: a client that moved costs one more hop,
and everybody else none.

| What comes | Where it goes |
| --- | --- |
| Any long header: a first packet with the client's own ID, the rest of the handshake, one that answers a Retry | The core of the addresses. A client may not move before its handshake is confirmed (RFC 9000 9), so they all meet there, without a table |
| An unknown version | The same core answers with Version Negotiation, as one core does today |
| A short header with an ID that this core has | It is there |
| A short header with an unknown ID that names another core | Copied once into that core's ring, as a frame for it alone. It never goes on from there |
| ... that names this core | A stateless reset, within the limit |
| ... that names no core | Offered to the connection at its address, as the client's own reset (10.3.1); else dropped and counted, without an answer |
| Too short, or malformed | The core of the addresses drops and counts it |
| Parts of a datagram | Core 0 drops and counts them at such a port: QUIC forbids them (RFC 9000 14), and joined on one core they would let a stranger choose it |

A datagram that finds a ring or a socket full is lost and counted, and QUIC sends it
again; nobody waits. A core that has left takes none: dropped and counted.

What would be new:

- `net-config`: on the socket of `bind_beside` a call that gives a datagram to another
  core. It writes the frame anew, for the ring that is there.
- `quic`: `core_names`, from the branch: an ID is the core's number and 6 random bytes
  under a keyed permutation of all 8, so nobody else can link two IDs or read the core. An
  endpoint that gives out such IDs, and a driver that asks a socket which has that call.
- `web-server`: the secret of the names, made once for all cores, and clients may move
  where the socket can hand on. Linux and Windows stay as they are.

What a stranger can do:

- Core 0 does for each datagram what it does today: one hash and one copy. The core of the
  addresses adds a look-up, four short hashes and at most one copy.
- With one address and port, or with an ID seen on the way, one core can be flooded. That
  is so today for TCP. The other cores go on, but share core 0 and the cable.
- To open connections on one core only, a stranger has to learn which ports lead there.
  The hash is keyed, and resets do not tell, since the ID alone decides them. A Retry
  does: a core asks for one after 256 handshakes without a proof. Response times may, too.
  What is won is one slow core.

What it costs others: programs with `net::machine` and one core are to grow by nothing.
A machine on several cores without `web::h3` gets one comparison in the path of the parts
of a datagram. The shop's image is one program for one core and for many, so it grows by
the feature that it chooses; on one core it makes plain IDs and has no ring.

## A SYN that was sent again

Once in 20 quiet bursts against the image on KVM (run 16, 2026-12-29), with no drop in
`tcp_syn_dropped`. Whether the card's receive ring, the tap or the machine's own stack lost
it is not known.

## The shares of an image on KVM

The shop as an image was asked for 25, 50 and 75 % of its processors with its 35 rows
(2026-12-30, 128 connections, the shared computer at a load of 10 to 22). The load tool
was the Windows program, but the Linux one for HTTP/3.

On one core all five ways reach all three shares. Those of HTTP/2, with and without TLS,
missed one of three even when looked for again (28.8 % and 55.5 % for 50 %). At a fixed
1,700 requests a second by HTTP/2 the vCPU's thread ran 0.20 to 0.31 s of each of 26
seconds, while the image said 0.23 to 0.76: it takes the time in which it stands in line
for its processor for work. The page says so beside the shares.

On 4 cores 25 % is reached, and 50 and 75 % are not, whatever the way:

| Way | At most, of 4 processors, in each of two looks |
|---|---|
| HTTP/1.1 | 30.3 and 34.0 % |
| HTTPS | 31.6 and 33.5 % |
| h2c | 28.1 and 28.7 % |
| HTTP/2 | 33.2 and 33.8 % |
| HTTP/3 | 25.0 and 32.6 % |

Core 0 says that it is full then, and it is the one that has the network card. The threads
of the other three ran 0.04 to 0.31 s of each second. What is asked matters little: by
HTTP/1.1 `/plaintext`, one row and 35 rows gave 5,600 to 8,700 requests a second. What of
core 0's time goes into QEMU's card and what into the native stack has not been counted.

One request in `browse` by HTTP/1.1 took 2.04 s. In 24 runs of it, 18 with 32 connections
and 6 with one, the longest answer was once 2.24 s; in that run WSL counted 51 overflows
of a listen queue and 29 SYNs sent again. QEMU's own network lets one connection wait at a
port, so that is the likely cause, and not the only one of a long answer: four more runs
had one of 0.9 to 1.5 s, three of them without an overflow.

## A second without calls on 4 cores

`shop_image_qemu`'s case on 4 cores failed once in a merge round (2026-12-30, main's
image, load 14; the next 4 passed): in its second of calls to `/plaintext` the busiest
core computed 0.18 % of the time. Not explained. The test says now how many calls it made,
and which was the longest.

One client asked the image again and again, 3 to 5 s after each start, with quiet times
between, with a capture of QEMU's wire. Main's image and the one with HTTP/3 on every core
ran side by side, four machines at once on 8 processors:

| Beside it | Starts of main's image | Slow calls | Of the other | Slow calls |
|---|---|---|---|---|
| builds, all at low priority | 60 | 3 | 60 | 1 |
| 6 programs that compute, at low priority; the machines not | 40 | 0 | 38 | 0 |
| the same, the machines at low priority too | 60 | 0 | 60 | 0 |
| 8 programs that compute; the machines at low priority | 34 | 0 | 34 | 0 |

The test itself passed 20 times of 20 with the second image, beside builds.

Slow is over 150 ms in the first row and over 100 ms in the others, where the longest was
81 ms. The four came within 48 s, in three of the four loops, and none lasted a second:

- In two the image had answered within 0.3 ms, and QEMU's network or the client took that
  up 186 and 476 ms later.
- In two the image was late, 217 ms for a call after a quiet second and 257 ms for a SYN.
  Nothing was sent again, so no frame had been lost.

Suspected: the whole computer stood still for moments, since both sides were late in the
same minute. It would be wrong if a slow call comes while the processors of QEMU got their
time (`/proc/PID/task/*/schedstat`) and a program that only sleeps 5 ms at a time was not
late. The first was watched in the last three rows, the second in the last and in half of
the one before, and nothing was slow there. A core that
sleeps through its interrupt would look like the last two calls and is not ruled out.

A resend after 200 ms before each quiet time in such a capture is no fault: QEMU's network
holds its acknowledgement back that long.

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
  it costs, so the page is to have that call beside `/me`. After five time-outs within two
  seconds it leaves memcached alone for ten. So the shop gives it 10 s to connect, its
  own time, and 9 to read, and stops waiting by itself after one.

## Open in the two servers

**A client that left Tokio's server while it wrote** (mended 2026-12-30). When its request
was a sign-in, a sign-out or `/updates`, the pool got a connection back that still owed an
answer. The next one who wrote waited behind it: with the row locked, a stranger's order
had no answer for 20 s. And the token of a sign-out could stay in memcached. Each of them
now takes a connection first and then runs in a task of its own, as an order did. The case
`while_it_writes` of `conformance.py` fails for the server before it at all three calls;
vtr's and ASP.NET Core's passed it as they were.

What that case does not ask: 100 clients sign out and leave while the rows are locked.
vtr's server and ASP.NET Core's let all 100 sign out in the end, one after the other,
before clients who are still there. Tokio's now drops those who had no connection yet
(`OfTokio`). The contract asks for neither.

**A call beside the password hashes that took as long as they:** ours, and no server's.
WSL cannot reach Windows' 127.0.0.1, so `beside.py` carries the connections of the cases,
and one Python thread of it takes them one after the other. Tokio's server on Windows, 100
wrong passwords at once and a new connection behind them, 2026-12-30:

| Asked by | Load | Rounds | New connection's answer after: median, longest |
|---|---|---|---|
| `beside.py` | 7.9 to 9.8 | 25 | 84 and 126 ms |
| `beside.py`, 8 more programs that compute | 15.9 to 17.4 | 25 | 257 and 522 ms |
| a program on Windows itself | 2.9 | 100 | first answer 0.5 and 17 ms |
| the same, 8 more programs that compute | 7.6 | 100 | first answer 0.6 and 16 ms |

All hashes together took 543 to 661 ms. In the first two rows the connection was not yet
taken for all but some 15 ms of its time. No measured load goes that way. The case makes
its connection first; an old one was answered after 59 ms at most (ASP.NET Core, 50
rounds). ASP.NET Core failed the changed case once on 2026-12-29 and once on 2026-12-30:
the second time every other call took 106 ms, 90 hashes 7.3 s, and the load was 15 to 20.
Then it passed 12 of 12 runs (load 10 to 13), so other programs are suspected and not
shown. The case asks up to three times now; a server that lets calls wait does so each
time. At Windows' normal priority, where the server is no longer behind `beside.py`, the
other calls did wait: ASP.NET Core failed 16 of 17 runs (11 to 24 ms for a call), Tokio 2
of 5 and vtr 1 of 5. The contract is asked at the low one. Whether a call beside logins
waits at normal priority without `beside.py`, the row `browse-login` says.

**A wrong password that took more work than an unknown email,** on ASP.NET Core: .NET
compiles its methods again beside the first calls, and that work was counted to whichever
password came then. Ten sign-ins, in millions of cycles, six or eight fresh starts of 60
calls each, without the first 20 calls (load 4.6 to 6.7, 2026-12-30):

| Server | Least | Most |
|---|---|---|
| ASP.NET Core | 423 | 831 |
| the same with `DOTNET_TieredCompilation=0` | 413 | 480 |
| Tokio | 456 | 526 |

A ratio of two, as in the run that failed, did not come again in these. The case now asks
by turns, four times five calls of each, and compares the least: 10 of 10 runs passed,
in which five calls took 195 to 581 million and the least of four 195 to 241. The case of
the right password does the same.

**A run without a verdict** cannot be explained any more. Its like now leaves its output
and the logs (`kept_output.py`).

## Tokio stands still on Windows

Windows does it at our low priority, and not Tokio: the server or the load tool is ready
to compute and gets no processor for 50 to 500 ms. Tokio's server and vtr's show it also
since they call the databases without WSL's relay; the older files have it for ASP.NET
Core's too. It was seen first in the whole table of 2026-12-30 (one processor, databases
in WSL):

| Row | Asked a second | Due | Answered in time | Longest answer |
|---|---|---|---|---|
| `me` at 75 %, http1, second try, 4 s | 11,556 | 46,038 | 44,940 | 201 ms |
| `me` at 50 %, h2c, 1 s | 6,265 | 6,117 | 5,185 | 272 ms |
| `queries` at a set rate, h2c, 1 s | 200 | 194 | 150 | 390 ms |

In the first row exactly the 1,098 missing answers took 180 to 201 ms, and none took 50
to 180. So nothing was answered for some 190 ms, from about 95 ms before the end, and then
all at once. The server used 72.8 % of its processor and the databases 22 %; the load tool
was at most 0.7 ms late for 99 of 100 requests.

Afterwards, 2026-12-30, each server alone at the rate asked, 32 connections, 4 s a run,
the server on processor 4 and the tool on 6, other agents at work on the PC. A small
program beside each run looked some 1,000 times a second at whether the threads of both
waited or were ready without a processor:

| Server, `me` | A second | Runs | With answers over 100 ms | Longest | Load |
|---|---|---|---|---|---|
| Tokio, http1 | 9,000 | 149 | 17 | 310 ms | 4.3 to 15.1 |
| Tokio, h2c | 6,000 | 15 | 1 | 190 ms | 3.9 to 6.0 |
| vtr, http1 | 9,000 | 20 | 1 | 145 ms | 2.7 to 8.6 |
| ASP.NET Core, http1 | 2,200 | 15 | 0 | 56 ms | 2.7 to 6.6 |

- **Who has no processor:** within the worst 200 ms of a run, the server or the tool was
  ready and did not run for 55 to 200 ms in 16 of Tokio's 17 slow runs by http1, and for
  32 ms in the median of the other 132. In the slowest one the server had none for 292 ms
  at a stretch. In 10 of the 16 it was the tool more than the server. The 17th (113 ms)
  is not explained.
- **Who has it instead:** suspected are WSL's virtual processors. Over 20 s they took 3.4
  to 3.6 of the 4.2 to 4.4 processors that were busy, at Windows' normal priority; our
  programs run below that, so as not to disturb who sits there, and Windows puts WSL's
  where it likes. Which program had the processor in such a moment was not seen: that
  takes an administrator. Against it speaks that four more computing programs in WSL
  changed nothing (6 of 35 runs with them, 5 of 35 without).
- **No network is needed:** a program that computed for 0.3 ms each millisecond, at the
  same low priority, missed 8 % of its time on processor 4 within 10 s, 381 ms at a
  stretch, and none on processor 20.
- **It is no delayed ACK and no retransmission:** Windows sent no TCP segment again in any
  run with an answer over 100 ms. The databases' threads in WSL waited for a processor for
  36 ms at most at a stretch, where that was looked at.
- **vtr and ASP.NET Core in the older files:** vtr's `db` by HTTPS had 22 answers over 100
  ms (200 at most), ASP.NET Core's `me` 1,210 (146 at most). Tokio's `/plaintext`, which
  asks no database, had 32.

**Our own low priority lets it happen; at normal priority no answer took 100 ms.** One
start of Tokio's server, `me` by http1 at 6,000 and 9,000 a second, 4 s a run, the three
ways in random turns, in two rounds on 2026-12-30 (load 2.5 to 10.7):

| Server and load tool run at | Runs | Longest over 50 ms | Over 100 ms | The longest of all |
|---|---|---|---|---|
| low priority, as in all runs above | 31 | 9 | 3 | 545 ms |
| normal priority, the same processors | 29 | 2 | 0 | 66 ms |
| the same, databases on one processor of WSL, not two | 30 | 1 | 0 | 55 ms |

In the run with 545 ms the server had no processor for 523 ms at a stretch. That the
databases had less of WSL made no difference that so few runs could show. The 53, 55 and
66 ms at normal priority are not explained. Only Tokio's server was tried so.

`queries` at 200 a second by h2c, tried again at low priority without the relay: 45 ms at
most in 20 runs of 4 s (load 6.2 to 10.1). How much the relay added was not measured: the
runs with it were not made again. ASP.NET Core at 5,000 a second, more than it could
answer at first, had one run with 354 answers over 100 ms, 768 at most, that this does not
explain: neither the server nor the tool was without a processor for long.

For who measures on Windows: the server and the load tool of a measured load run at normal
priority (`beside.at_normal_priority`), a trial and the check at the low one, where nobody
judges a longest answer. The load tool cannot tell on Windows that a thread stood in line
(`lines_are_told()`), so many starts by turns are still needed, and one longest answer
says nothing about its server.

## A start by HTTP/3 that nobody answered

Once in a table of 2026-12-30 (ASP.NET Core on Windows, `queries` at a set rate, the
databases on Hyper-V, the PC at a load of 10 to 15) the load tool said after 5 seconds
that nobody answers. Among 440 files of rows by HTTP/3 on Windows that lie on this PC, 169
of them ASP.NET Core's, it is the only one.

Then each server was asked anew for its first answer, at Windows' normal priority and at a
load of 8 to 19. "Beside a load" is `json` with 32 connections, as many as are answered:

| Handshakes | ASP.NET Core | Tokio | vtr |
|---|---|---|---|
| one after another | 17,760, longest 149 ms | 8,044, 23 ms | 9,019, 14 ms |
| beside a load | 6,924, 403 ms | 7,567, 78 ms | 7,395, 24 ms |
| each by a program of its own | 3,500, 36 ms | 1,500, 22 ms | 1,100, 16 ms |

None of 62,809 failed, and none had to be sent twice.

- **Not the port:** the same server had answered by HTTP/3 12 seconds before.
- **Not a packet sent once:** the tool sends 4 datagrams in 5 seconds: at once, after one
  second, and after two more.
- **No refusal of MsQuic's was seen.** One would be told as `CONNECTION_REFUSED`.
- **The tool gave up too early when it stood still itself:** its limit went by the clock.
  With the tool stopped for 6 seconds while the answer lay in its socket, it gave the same
  sentence word for word. It counts its own time now (`patience.hpp`), for each protocol.
- **Suspected, not shown,** that this was the cause that day. The next two rows of the
  table, by HTTP/1.1 and HTTPS, took 6.2 and 5.0 seconds where 3.2 are usual, and in the
  second the tool was late by 173 ms (P99): the computer had no processor for it. A server
  that stood still for 5 seconds would look the same. The sentence tells the datagrams
  sent and received now: fewer than 4 sent would mean the tool, 4 and no answer the
  server.
- **Not tried:** with the databases on Hyper-V, and after a pause of ten seconds and more.

## Open in the check of every cell

**ASP.NET Core with 20,000 connections by HTTP/1.1** (Linux, 2026-12-29, other work on the
PC, one processor for the server) was refused by the load tool, since the shop asked
memcached for few of its sessions. The cause was ours: `Program.cs` gave Enyim one second
to connect and to read. A full server needs longer, Enyim then called memcached dead, and
its log said so for 10,322 look-ups of one run and 15,722 of another. With Enyim's own
10 s, and a wait of one second in `Sessions.cs`, no run said it. By starts: 3 of 5 were
refused before, 0 of 4 after. What is left:

- The server answers fewer requests than before, about 1,100 a second and not 1,600, since
  it now does the work that it left out. In a run some 12,000 look-ups still wait a second
  for one of the 1,000 connections to memcached and then ask PostgreSQL.
- Whether the one timer more for each look-up can be measured on `/me`: two starts of each
  on a busy computer differed by more than that.

**How long the whole table takes,** against its limit of ten minutes: on Windows 13.5 with
vtr's shop by two ways, and vtr's by four took 11.9 alone. On Linux, at a load of 24, vtr
by four ways took 9.7, and the other two were stopped after 10.3 with 14 cells to go.

## Windows from a fresh checkout

2026-12-30, from a clone built from nothing, with the databases in WSL and other work on
the PC (load 15 to 20). No number of these runs says how fast a server is.

| Run | At | Result |
|---|---|---|
| `suite_check.py --windows`, two at once | b489a35f5 | 567 of 576 cells |
| its cells for shares again, one at a time | b489a35f5 | with these, 571 of 576 |
| `suite_contract.py --windows`, five ways | b489a35f5 | one case failed, once |
| `suite.py --try --windows --rows all` | c9a8f70f9 | 18 of 20 rows whole |

- **Two cells of 10,000 connections** with vtr's shop were refused: too few free ports.
  The check waited until fewer than 3,000 ports waited, and the load tool also leaves
  4,096 to others. The check now waits for both (`suite_check_test`). Both cells, HTTP/1.1
  and HTTP/2, then worked in the check (56 s, normal priority, load 5.7 to 6.6).
- **Shares of the CPU:** 7 cells failed, and alone 3: vtr by h2c (63.4 % at most) and by
  h3 (60.3 %, which had passed before), ASP.NET Core by HTTP/1.1 (46.9 % where 75 % was
  asked). Which cells fail changes from run to run. Suspected: the busy PC. The same
  cells on a quiet one would show it, or that it is wrong.
- **The contract's case about password hashes** failed with ASP.NET Core's shop at normal
  priority in 11 of 12 repeats and at low priority in none of 12; Tokio's failed there in
  2 of 5 and vtr's in 1 of 5. It now fails when the other calls wait in each of three
  rounds (`databases_test`). The contract runs at low priority.
- **Tokio's row `plaintext`** was left out, since the server's port was in use (error
  10048). `Beside.cs` had it from the range that Windows gives to outgoing connections,
  and now takes one from 20000 to 49151 (`beside_test` reads the range from the source,
  since only Windows runs it). The row alone, at 84ae8ff7b, then worked by all five ways,
  after a second fault: `beside.exe` was to be replaced while the server ran from it,
  which comes after each change of `Beside.cs` (now made first, `beside_test`).
- **Tokio by h2c** answered one request with another status, as 503, while it warmed up
  for the row of 2,000 connections: in 1 of 4 runs. Not explained; see below.

### Where Tokio's shop says 503

The warm-up does not use the row's 2,000 connections. It has 64 by each of the five ways
at once, for a second, and the load tool waits 2 s more for the last answers. The shop had
20 connections to PostgreSQL, 5 of them lent to who writes.

| Why it says 503 | After | Can it have been this |
|---|---|---|
| No lent connection is free | 15 s | no: the load is over after 3 s |
| A new lent connection cannot be made | at once, or 15 s | yes, at once: one call fails |
| A statement fails, or its connection ends | at once | yes, on a lent one; on a shared one all calls that wait there fail |
| No shared connection is left | at once | no: all 15 would be gone |
| No random number for a token | at once | no: `browse` signs nobody in |

memcached is none of them: after 1 s it counts as a miss. So the suspect is a lent
connection that was not made or that broke. It did not come again in 33 starts of the same
warm-up (2026-12-30, load 5 to 7, normal priority), with the server's and PostgreSQL's
logs read after each. Whether a busy PC brings it is not known.

**The three servers** (read in the sources, not run): a call waits for a free connection
15 s at Tokio, 15 s at ASP.NET Core and 30 s at vtr (`database_config::within`), then it
is a 503 for each. ASP.NET Core's and vtr's are their libraries' defaults: Npgsql 11.0.0
has `DefaultTimeout = 15`, which covers the wait for a free connection too (its source,
`PoolingDataSource.cs`). Tokio's is our shop's (`CONNECT_PATIENCE`): it sets the pool's
`wait_timeout`, without which deadpool has no limit. When one new connection cannot be
made, Tokio's pool and Npgsql fail the call that asked for it. vtr's lets it wait for
another connection as long as one is there (`pool::not_opened`). The contract makes no
rule of it and names the three numbers (the lead, 2026-12-30). No server was changed.

**What a page shows of it:** a wrong answer fails the whole start, for every server alike.
A trial leaves the row out. A measurement makes the turn again once, and until now its
page did not say so: it names each such start and the reason now (`suite_test`). The
server's own words stay in the folder, in `said-NAME.txt`.

**A load without an answer in its time** (2026-12-30, in the Ubuntu machine): 2,000
connections to ASP.NET Core by HTTP/3 had no request answered within the second of load,
and the last answers came 2.02 s after its end. That was kept as a rate of 0 and ended the
trial's page. It is a failed start now, in a folder begun earlier too, and a trial loads
for 3 s with 1,000 connections or more (`suite_test`, `compare_test`).

**Refused connections** (2026-12-30): ASP.NET Core by HTTP/3 with 2,000 connections on one
processor of the busy PC failed in two of two starts. In one the load after the full one
was refused, in the other 500 connections were, and 23 of 3,042 requests were lost.

- **What refuses, by the source of MsQuic 2.6.0:** a worker whose work has waited for over
  250 ms on average (`MaxWorkerQueueDelayUs`) takes no new connection.
  `QuicRegistrationAcceptConnection` says `CONNECTION_REFUSED`, and `binding.c` drops a
  first datagram without a word, which our tool tells as "no answer in 5 seconds". The
  average begins anew when the worker has nothing to do. .NET's listener says the same
  word when `Backlog` is full, but that is 4,096 here, more than all connections of the
  row. Not counted inside MsQuic.
- **No setting for it:** Kestrel's `QuicTransportOptions` has none, and MsQuic's own is
  documented for Windows' registry and for programs that call it themselves.
- **The others:** quinn lets 65,536 new connections wait, and vtr's endpoint refuses for
  want of a place or memory, neither by a time.
- **What was ours:** the tool opened 64 at a time, but tried each once. The load began
  without those that were refused, and they knocked again on a server busy with the load.
  Now it begins when all are open (the load tool's README, "The load begins when all
  connections are open"), the same for every server. Without a refusal that costs no time.
  A start in which the server still did not take all is a failed one, and the page says how
  many it took.
- **After it** two of two starts were whole, on the same busy PC. In one of them the server
  refused 352 times first, and no request was lost.
- [ ] The row again with each server on a quiet computer, and with more processors.

## 10,000 connections by h2 on Hyper-V

The shop's image on one core, `browse`, 12 s, one run each on 2026-12-29:

- Before `postgres` served by turn: 4,847 connections never had an answer.
- With it, and a load tool that gave up 2 s after the end: 2,430 requests a second, 21
  connections without an answer.
- The same with a load tool that waits as long as answers come: 2,000 a second, half of
  them after 4.06 s, the last one 3.85 s after the end. 1,234 requests were lost with
  their connection, 690 were dropped without a word and sent again, 703 never had an
  answer, and neither had 1,215 of the connections. By HTTP/1.1 all is well at 13,970 a
  second.

The machine said once that memcached says nothing, and then that it answers again. At its
end 13 handlers still waited for PostgreSQL. Under KVM no request was lost in five runs at
1,813 to 2,788 a second. A server that is only slow must not lose anything, so this is a
fault, and its cause is not shown yet.

A run with counters on Hyper-V: 386 requests a second, 5,338 connections without an
answer. The loop came back late seven times, by 50 to 135 ms. The card counted no lost
frame, but 1,948 segments came out of order, 2,786 were sent again, 86 time-outs ran out,
and the clients reset 7,084 connections. 653 questions to memcached waited up to 2.8 s,
then it was called silent. The joiner had 16,353 bytes under way, of the 16,384 that our
receive window lets it have. Much of this was the counters' own doing: they printed a line
for each connection on the core that serves. Under KVM with 1,000 connections by h2 the
image did 531 to 920 requests a second with them, in five runs, and 4,501 to 4,517 with
counters that say a few lines every 2 s, in three. So it has to be run again with those.

What is known, and what each is worth:

- **RAM between 3 and 4 GiB was uncached,** by our own page tables, which took that GiB
  for devices. A machine of 4 GiB on Hyper-V has most of a GiB of RAM there. In seven runs
  with a profile a load took 89 ns in the runs by h2 (1,196 to 2,133 requests a second),
  in 8 MiB as in 512 MiB, and 18.5 and 49.8 ns in the one by HTTP/1.1. Under KVM with
  memory laid out so (`pc`, 3500 MiB) it takes 83 to 88 ns there, in 32 KiB too, and 0.9
  to 1 ns elsewhere. Repaired in `x86_64` (`map_ram`, `cached_ram_qemu`), and that ended
  the slow runs: in three pairs on Hyper-V (2026-12-30, two processors, a load of 1 to
  2.5) the shop did 1,875 to 2,014 requests a second without the repair, lost 1,891 to
  2,577 in each run and had half of the answers after 3.3 to 3.9 s; with it 18,806 to
  19,027, none lost, half after 0.52 s. The databases are then the limit, and the server
  has a third of its time left. The count on Hyper-V itself, by `hyperv_cached_ram_demo`
  with 4 GiB (2026-12-30): of 1,048,348 pages of RAM in 28 ranges none is uncached,
  229,244 of them are between 3 and 4 GiB, and a load in 32 KiB takes 0.87 to 1.01 ns
  wherever it was tried. Nothing warned of a lack of tables.
- **memcached was given up though it answered late.** Its patience began when the question
  was asked, whatever came meanwhile. Repaired in `memcached`: a server that answers is
  not silent, and a program that was away reads before it judges.
- **Long passes of `stack::poll()`** are not the cause. A bound on them was built and
  taken out again: requests got lost with it and without it ([what it gave and
  cost](phase-16-details.md#stackpoll-in-turns-of-a-millisecond)). Under KVM the frames go
  when 10,000 clients begin at once, on 1,256 places, and at the end. TCP repairs all.
- **Passes up to 0.7 s under KVM were the host's,** which gives a guest its memory page by
  page and does not count that as stolen time. Give QEMU `-mem-prealloc` for a trial. What
  was ours was an accept loop: 33 to 39 ms at a time.
- **Frames that Windows drops before our card's count** were the first suspect, and were
  never shown. The receive buffer of 1 MiB (`adapter_options::receive_pages`) holds some
  500, and 10,000 clients begin at once. At the end of three runs with 15 MiB no segment
  had come out of order; in nine with 1 MiB it was 556 to 8,148, all of them with the
  uncached RAM. The shop keeps 1 MiB: since that repair it loses nothing with it in four
  runs, and 8 MiB would cost each machine 7 MiB more for no gain that anybody has measured.
  Whether segments still come out of order was not counted since. Windows counts the
  frames, for each adapter of a machine: `typeperf.exe -si 1` with
  `\Hyper-V Virtual Network Adapter(*)\Dropped Packets Outgoing/sec`, and `Incoming`. It
  takes its list of adapters at its start, so it has to begin after the machine is there:
  in seven runs it began before, and its zeros say nothing of our card.
- **The joiner's window**: [phase 16](phase-16-details.md#a-receive-window-that-grows). 64
  KiB for every connection was worse: 376 requests a second in one run, the last answer
  14.2 s after the end.

Thirteen runs with the quiet counters and `memcached`'s repair, 2026-12-29 and 30. Seven
lost nothing, and it was thought to be repaired. Then came six by turns, with the bound on
`stack::poll()` and without it:

| Run | Requests/s | Lost with their connection | Connections never answered | P50 |
|---|---|---|---|---|
| with 1 | 1,467 | 994 | 994 | 5.2 s |
| without 1 | 1,877 | 2,846 | 2,909 | 3.5 s |
| with 2 | 1,446 | 0 | 0 | 6.7 s |
| without 2 | 1,811 | 768 | 825 | 4.7 s |
| with 3 | 2,013 | 1,742 | 1,806 | 3.6 s |
| without 3 | 2,056 | 2,613 | 2,613 | 3.4 s |

So mostly whole connections get lost that never had a first answer. Our stack's counts say
nothing of an end until the load is over: none aborted, none timed out, 9 reset. No
connection was made anew within the 12 s, so they were lost late. That would fit a
client's first data that is dropped each time it is repeated, until Windows gives up. Not
excluded: the server closes them itself for want of a buffer, which that console did not
count.

## WSL's relay stands still

What a program on Windows says to 127.0.0.1 of WSL goes through a relay of WSL's own. When
much goes both ways at once on one connection, it stands still for good. A program with
nothing of vtr's in it showed that (`relay_try.py` at d24616f74, 3.6 million questions to
memcached on one connection, 2026-12-30). Runs that stood still, by the questions of 89
bytes that had no answer yet:

| Without an answer at most | Windows' 127.0.0.1 | WSL's own address |
|---|---|---|
| 4,000 | 0 of 4 | not tried |
| 10,000 | 1 of 4 | not tried |
| 18,000 | 6 of 6 | 0 of 2 (3.3 s for all) |
| 40,000 | 6 of 6 | 0 of 2 (1.9 and 2.0 s) |

One question alone took 99 to 121 us at WSL's own address and 168 to 183 us at Windows'
127.0.0.1. So the databases listen on that address when servers on Windows or a machine
use them, and every server calls them there itself.

Until 2026-12-30 programs of the suite stood on that way for the machine on Hyper-V: a
joiner on Windows and `each_way.py` in WSL. They were taken out by the owner's word of
that day: "i don't want a proxy. don't do that.", and "this is a benchmark, i can't
believe you would taint it like that."

## What fills a machine on Hyper-V

`cached-queries` by HTTP/1.1 at full load on one core, 128 connections, 12 s, one run each
on 2026-12-30, with other work on the PC (load 3 to 5). The machine counted, for a second:

| Rows | Requests | Its core | The tool's threads | Frames in | Frames out | Halts | Mean of a halt | Interrupt to first frame |
|---|---|---|---|---|---|---|---|---|
| 1 | 81,222 | 54.5 % | 61 % | 82,233 | 82,199 | 9,573 | 47 us | 13 us |
| 35 | 99,112 | 92.7 % | 65 % | 102,775 | 102,682 | 2,198 | 33 us | 13 us |
| 100 | 40,612 | 66.8 % | 27 % | 65,392 | 124,077 | 5,114 | 65 us | 41 us |

The card never refused a frame, no segment waited to be sent, and nearly every halt was
ended by the card, so with 1 and 100 rows the machine waited for requests. What lies
before it is not told apart: Hyper-V's switch, Windows' TCP, or the load tool. One bound
of so many frames a second does not explain all three rows, since 1 row passed fewer
frames than 35. The shares were not looked for, and no other way than HTTP/1.1 was tried.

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

## What the check does not show yet

- Hyper-V's machine runs on processors that Hyper-V chooses: `tools/hyperv/` cannot bind
  it. Its times are not comparable with the programs' until it can.
- At one rate a request costs that machine 1.5 to 1.7 times as much in some seconds as in
  others, by its own count, and it answers less then. In the row `shares` of 2026-12-30
  (2266ec166, `cached-queries`, the databases in `vtr-databases`) 18 % of 105 pairs of
  neighboring looks at one rate were over 1.35 times apart. The same afternoon, by `json`,
  without that second machine and at an earlier commit, none of 25 were. Open, and shown
  neither as a defect of vtr's nor as anything else's. `suite_check.py` calls such cells
  `open`.
  - The same evening it came again in that row (21:22 to 21:24), and in no load whose rate
    was held for 20 runs of 2 s: 0 of 114 neighboring runs were over 1.35 times apart at
    40,000 a second, with the second machine off, idle and in use, and 0 of 57 at 72,000
    `cached-queries` a second (8.1 to 9.8 us a request). The dear seconds did not come in
    these runs, so they do not say what those are.
  - At 72,000 a second the time of the machine's processor still moved between 50 and 64
    %. The computer's processor 4 moved with it (0.87, 0.96 and 0.83 in three runs), at 64
    to 68 % on average. Its neighbor in the same core, 5, stood at 89 % and did not. The
    load tool may run on 2, 4 and 6 alone, so 4 is probably a thread of it. Which
    processor the machine was on is not known: 8 and 9 took turns, and neither moved with
    it alone. So a busy neighbor is neither shown nor excluded.
- By h2c its one processor was at 78 % by its own count when it answered all that it
  could, 94,055 `cached-queries` a second (2026-12-30, bbc578bdb). At 90,176 a second half
  of the requests took over 20.2 ms, with 128 connections. Windows' side of the switch was
  at its limit:
  - Without a set rate HTTP/1.1 and h2c, with 128 and with 512 connections, all stopped at
    91,000 to 97,000 a second. The machine said 73 to 82 %, and Hyper-V 76 to 84 %.
  - In every full second one logical processor of Windows was busy for 96 to 100 %, and
    with nothing but deferred procedure calls and interrupts: 81 to 115 %, as the two
    counters are read a little apart in time. It was processor 3 in the first second and 5
    after. The load tool's processors stood at 55 to 85 %.
  - The load tool sees this itself now, and such a share is "in part" with that reason.
  - [x] Seen on Hyper-V (2026-12-31, 1e9ff46a5): HTTP/1.1 at 93,548 a second with
        processor 5 at 98 % and the machine at 70.8 %, h2c at 92,364 with 100 and 76.2 %.
  - A run above its share is no longer told so. By that h2c's 75 % is a fault: 76.2 % were
    measured, and the rate was not held. So is the one of 2026-12-30, with 84.8 %.
  - [ ] Limitation: whether 75 % by h2c is a fault or "in part" is chance, as long as the
        way to the machine is full near that share. No further rule is made for it.
  - [ ] Limitation: a machine with a full core is told as "at most 52 %" of a share of
        50 % that it did not hold. A result says so of a program too.
  - [ ] Not explained: 149,009 a second went through over HTTP/1.1 at 21:22 that evening.
- With four processors by HTTPS it was told to wait for something else, with core 0 at
  88.8 and 89.6 % (2026-12-31, ca3c28e8c). A core counts as full over 90 %, and that
  stays: with 128 connections it did 112,845 requests a second with core 0 at 88.8 %, and
  in the next look 130,488 with core 0 at 88.0 %.
  - Such a machine is now looked at for four times as long before the load tool says that
    a core is full or that it waited, and the reason names the core, the load tool and
    Windows' busiest processor for devices.
  - By that look its core 0 was full, at 93.0 % (1e9ff46a5). By h2c nobody was: such a
    share is "in part" now, and the question is phase 16's
    ([numbers](phase-16-details.md#core-0-of-an-image-on-several-cores)).
  - [ ] A machine with one processor is called full from 85 % on. Nothing measured shows
        that this is right between 85 and 90 %.
  - [ ] Limitation: "nobody was full" has no lower bound, so a machine that a lock of its
        own keeps at 5 % is told so too. The numbers stand beside it.
- Its shares of four processors by HTTP/3 were not found, since the load tool had two
  threads and was full. It has a third one when the databases have their own machine;
  that has not run on Hyper-V yet.
- That machine ends early only by a line on its console: one that hangs stays for the 30
  minutes that it was started for.
- `conformance.py` with a server on Windows leaves some 7,800 connections in `TIME_WAIT`
  for two minutes, of 16,384 ports that the whole computer has (2026-12-30: 19 before the
  run, 7,789 behind it, nearly all on loopback, 6,237 of them to three neighboring ports).
  Suspected: `Beside.cs`, which carries each connection to the server, closes first; the
  programs behind the ports were not looked up. If so, it should end with a reset where no
  case asks how a connection ends. Until then `conformance.py` waits before each way while
  more than 3,000 ports are taken.

## How every program is to end with the suite

On Linux the kernel ends each program when the one that started it has gone
(`database.ends_with_us`), and Ctrl+C ends them in order. On Windows
`servers/beside/Beside.cs` puts itself and what it starts into a job object with a mask of
processors, and all of it ends when its input is closed.

Tried on 2026-12-30, cell by cell, with vtr's server and real databases. Two holes were
there, both after `kill -9`: `conformance.py` ran on with its server and databases when
`suite.py` was killed, and whatever `suite_all.py` had started when that was. Both are
closed, and so are the same starts in `suite_check.py` and `suite_trace.py` and the load
tool's on Linux. `suite_ends.py` tries the cells with real programs, and `suite_ends_test`
those of Linux with made-up ones. Then, in seconds until nothing was left:

| The end, during | A load, Linux | A load, `--windows` | The contract, Linux | The contract, `--windows` |
|---|---|---|---|---|
| Ctrl+C | 0.8 | 0.9 | 1.0 | 1.1 |
| the terminal closes | 0.9 | 0.9 | 1.0 | 1.2 |
| SIGTERM to the suite | 3.0 | 5.0 | 1.0 | 1.2 |
| `kill -9` of the suite | 0.8 | 0.8 | 1.1 | 4.2 |
| the load tool is killed | 0.3 | 1.4 | | |
| the server is killed | 1.0 | 8.3 | | |
| `beside.exe` is killed | | 1.2 | | |
| what carries a Windows program's input ends, and the suite | | 0.8 | | |
| nobody ends it | nothing left | nothing left | | |

- When the load tool or the server was killed, the page had the row as not measured, with
  a reason.
- From a shell bound to four cores nothing ran on others, and server, load tool and
  databases were apart during a load, as the first line had said. On Windows the server
  and the tool each had as many processors as that line says.
- **Left out,** since no cell needs it: a `systemd-run` unit in WSL, `--memory`, and an
  end of the Windows side when no line has come for 5 seconds.
- With the servers on Tokio and ASP.NET Core nothing was left either, in all 11 cells of
  Linux and all 13 of `--windows` each: 7 seconds after at the latest.
- **Not tried:** `wsl --shutdown`, which would end everybody else's work too, and a machine
  on Hyper-V, which ends by its own time.

## The long run, before its 20 minutes

Tried on 2026-12-30 with `suite_long.py --try --seconds 180` for each server, at a low
priority while others built (3 to 9 processors of other programs), so the rates say
nothing of the servers. Each ran to the end; the programs wrote no byte of their own.

| | Requests a second | Longest answer | Memory, first to last | Open files | Orders | Tables grew by |
|---|---|---|---|---|---|---|
| vtr, Linux | 10,082 | 854 ms | 7.91 to 8.84 MB | 95 | 90,841 | 25.7 MB |
| vtr, `--windows` | 8,936 | 1.90 s | 45.5 to 45.4 MB | 195 | 80,507 | 22.6 MB |
| Tokio, Linux | 6,439 | 2.69 s | 12.3 to 12.2 MB | 161 | 58,007 | 16.3 MB |
| Tokio, `--windows` | 4,218 | 1.74 s | 21.7 to 21.7 MB | 246 | 38,076 | 10.9 MB |
| ASP.NET Core, Linux | 2,494 | 2.26 s | 70.9 to 134 MB | 642 to 650 | 22,563 | 6.85 MB |
| ASP.NET Core, `--windows` | 2,218 | 1.86 s | 53.8 to 107 MB | 1,073 to 1,077 | 20,052 | 6.06 MB |

- **Its commands on the PC,** at a commit whose programs are built, on a quiet computer
  (the run waits two minutes for a load under 2, then refuses). The Linux computer's is in
  [its page](../briefs/linux-baseline.md#the-long-run):

  ```sh
  taskset -c 0,2,4,6,8,10,12,14 python3 -u benchmarks/suite/suite_long.py \
      build/res/long --division 1/2/4
  taskset -c 0,2,4,6,8,10,12,14 python3 -u benchmarks/suite/suite_long.py \
      build/res/long-windows --division 1/2/4 --windows --databases vtr-databases
  ```

  With `--servers vtr` one server alone. `--settings FILE` takes what `connections.py`
  found for the same division; without it each server has 20 connections to PostgreSQL,
  and the page says so. About 24 minutes for each server, twice that for one with a doubt.
  What the servers printed is in the folder, in `said-NAME.txt`.
- **The disk:** an order leaves 274 bytes in the tables; PostgreSQL's log keeps up to
  about 4 GB, and the customers' cold sessions take 0.6 GB. A run refuses to start with
  less than 9.6 GB free on one server processor. All of it is on the databases' disk, and
  goes at the next start of any part of the suite; the file that holds WSL's disk on
  Windows' own does not shrink again. Where the databases have a machine, its tables and
  logs are the ones counted (until 2026-12-30 those in WSL were, or the run broke off).
  Tried with `--databases qemu` and Tokio for 30 seconds: the tables grew by 275 bytes for
  each of 16,262 orders.
- **Not tried:** a run without `--try`, since the computer was never quiet; whether ASP.NET
  Core's memory stops growing, which three minutes do not show.
- **Not seen:** a file of a server on Windows by its name; what the server wrote is
  counted, as Windows counts it.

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
| HTTP/3 with many connections | `http3::server` looks through all connections in each turn; the QUIC endpoint no longer does (decision 0287) | `http3` | [phase 16](../phase-16-performance-loop.md), item 1 |

## A share that takes more connections

On Windows, with the databases behind a virtual switch, vtr's shop did not get to 75 % of
a processor with the 32 connections of `suite_check.py`'s row. Each connection waits for
its answer, so the most that a server can be asked is connections / answer time. At 30 to
40 us of work for a request 75 % needs an answer in 1.3 to 1.7 ms; at Tokio's 50 to 85 us
in 2.2 to 3.6 ms. Since 2026-12-30 the load tool asks with four times the connections, up
to 512, before it says that a server waited for something else (`more_connections()` in
`load/share.hpp`). That holds for every server and platform, and the row names the number.

- `suite.py` uses the number that each share's rate was found with, and at the one rate
  for all the largest number that any of the servers had. Before, nothing made 75 %
  reachable: its rows had 64 connections, and `connections.py` looks for the connections
  to PostgreSQL, not for those of the clients. Now 75 % is reached when up to 512
  connections are enough for it, and else the page has the reason.
- `suite_check.py` tries the shares at Windows' normal priority when one server alone runs
  there. In one pair of runs with 128 connections, not repeated in turns, vtr was at 97 %
  at the normal one and at 50 % at the low one, with a stop of 2 s in the second. Several
  servers beside each other stay low, and the page says so.
- The first look at a number of connections is measured a second after its load began,
  also with `--warm-up 0`, which `suite_check.py` uses for programs. From the start on it
  told too little, and 512 were taken where 128 do.
- Not run yet on Windows or Hyper-V with the real servers.

Not built: that the load tool says on Windows when a server had work and no processor.
`GetProcessTimes` and the cycle counts have only what it computed. Read from the
documents, not tried: `NtQuerySystemInformation` tells the state of each thread ("ready"
is in line), but of all processes at once, so it would have to be sampled, and its cost to
a measured run is not known; the exact way, Windows' tracing of context switches, takes
administrator rights. First: how long one such call takes here.

## While it is developed on this PC

The owner's rule for us, not the tool's: "you may now use 8 cores to do work"
(2026-12-29; 4 threads before). That is one thread of each core, processors 0, 2, 4 to 14,
for all our work together.

- An agent starts the suite, and all else, from a shell that is bound to them. In a quiet
  window the suite divides them, never two parts on one core: server 0, 2; tool 4, 6;
  databases 8 to 14, since with fewer the databases are full first ([the
  numbers](phase-12r-details.md#who-gets-which-processors)). The result file has the
  processors of all three. Beside other work it takes fewer, and tests in ctest take 2.
- Its builds use 4 jobs, and it runs with `nice`.
- The page of such a run says by itself that it was bound to 8 of 32 threads: the server
  has 2 cores, and what 16 would do it cannot say.
- Claude's reading: a run by an agent on more than these waits for the owner's word, since
  it can make the desktop lag.

## What a run takes of the computer

A thread here is one of the 32 processors that Windows counts, two for each core.

- **The default is every thread that the suite was started with:** a quarter for the
  server, a quarter for the tool, half for PostgreSQL and memcached. Who runs it wants a
  result, and a server is measured best with as much as the others leave it. That the
  database needs the most is a guess until batch 2 has measured it. `--division` sets the
  numbers. There is no limit on memory.
- **Before it starts** it prints what it will use and for how long: "32 threads of 32:
  server 8, tool 8, databases 16; about 6 GB; 9 minutes".
- **It never widens** the set of threads that it was started with. It passes the set on:
  to Windows as a number of threads, since the two systems do not share affinities; to a
  VM as its number of processors.
- **Memory** is reckoned before the start: connections, PostgreSQL's processes and its
  cache, and 19 MiB for each login at once. When the computer has less free, the suite
  says so and does not start.
- **One run at a time,** by the measurement lock.
- **A stop leaves nothing running:** Ctrl+C, a crash or `kill -9` of the tool, or a lost
  terminal ends all that it started, the databases too
  ([how](phase-12r-details.md#how-every-program-is-to-end-with-the-suite)). A VM is
  different: the installed runner takes no stop and turns it off when
  its time is over. So the image turns itself off when nobody has asked it anything for 10
  seconds.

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
  runs with 8, 16, 32, 64 and 100 find what suits each, and the page shows it. The fastest
  is taken, and among those within 3 % of it the one with the lowest P99. The 3 % are
  chosen. On 2026-12-30 three starts of the same setting differed by 13 % (vtr), 43 %
  (Tokio) and 13 % (ASP.NET Core), with other programs on the same processors in all nine,
  so that says nothing of a quiet computer. `connections.py`'s page has this difference
  of its own starts, and says when it is more than 3 %.
- **memcached.** Neither `memcache-async` nor `EnyimMemcachedCore` is known to share a
  connection between requests, so each may have as many as there are requests at once, up
  to 1,024. `EnyimMemcachedCore` gives up after 100 ms without a free one, which would
  look like a miss: its pool is made as large as the load.
- **The page** shows for each server the connections in use, the statements sent behind
  another, and the requests that waited for a connection.

## The databases' own machine

The servers on Windows and vtr on Hyper-V are to ask PostgreSQL and memcached in one
machine beside `vtr-test`, at its own address; those in WSL serve the Linux servers alone
(`benchmarks/suite/machine/README.md`). In this order:

1. The disk and its control in QEMU. Measured there on 2026-12-30: 1008 MiB of disk with
   391 free; its address 5 s after the start; the shop's data made in 13 to 30 s and
   started again in under 3 s; with TechEmpower's settings and no load, 581 MiB of its
   2 GB used. What it needs under load is not measured.
2. The same disk started as `vtr-test`, with the runner as it is installed. On 2026-12-30:
   its address after 16 to 21 s, two queues of hv_netvsc, the shop's data made in 10.7 s
   and started again in 0.3 s; left alone, it turned itself off after ten minutes.
3. The runner for two machines, its installer, and the fakes for both
   (`tools/hyperv/runner_check.ps1` and `tools/hyperv/install_check.ps1`, which need
   Windows and no Hyper-V); a fresh reader before the owner installs it, once. Its first
   look (2026-12-30) had nine findings: the runner is a task of the system's now, and
   reads its requests in a folder of its own. Its second look found that putting back what
   was installed before was itself a way to an administrator's rights: the installer
   deletes the old ones first, and everything when a step fails. All three runners are
   installed since 2026-12-30 and answered. The first try failed: the file of the old
   task gave administrators no right, so it could not be deleted
   (`tools/hyperv/README.md`, "Installing it"). `install.ps1` gives them that right now;
   the repaired one has not been run on a real scheduler.
4. The two machines reach each other over the Default Switch. Shown on 2026-12-30 by the
   table of 20:30, vtr on Hyper-V with `--databases vtr-databases`: every row that asks a
   database was ok in all five ways.
5. The suite uses it: conformance's relays give way to `netem` and `tcpdump` in the
   machine, a measured start refuses when either is active, and the page names the
   databases' place, cores, memory and kernel. On 2026-12-30, as `vtr-test`, the contract
   passed for the three servers on Windows over all five ways, both parts, each with one
   skip. The same day the machine carried a run of 67 minutes for servers on Windows
   without a fault, and a suite that was killed on `vtr-test` left nothing behind. The
   table of step 4 had 193 of its 197 cells ok, and the four others were shares, which
   have the words of `share_cell.py` since. The whole tables on `vtr-databases` passed on
   2026-12-31 at `1f4bda637`: 576 of 576 for the servers on Windows (41 minutes), and 190
   of 197 for vtr on Hyper-V (16 minutes) without a fault. There 6 shares say what was
   full, and one (75 % of one processor by HTTP/3, 69.2 % measured) moves too much to tell.
   `vtr-test` has no disk for the data, which lie in its memory: with 2 GB the whole table
   ended there with "No space left on device" once two servers had their databases in it
   (2026-12-30). It needs 4 GB and one server at a time; `vtr-databases` has a disk.
6. The old path is gone (`bbc578bdb`, 2026-12-30): WSL's address, its two fixed ports and
   the text on forwarding, and every program refuses servers on Windows without
   `--databases`. `suite_trace.py` and `suite_ends.py` take that option too.
   `database.environment_for()` makes the environment of the programs that the suite
   starts, and names to Windows what those there are to know. A folder of results with the
   databases in WSL and the servers on Windows gets its page from an older revision. The
   whole check of this path is this line, when it ends with 0:

   ```sh
   benchmarks/suite/suite_check.py build/one-way --windows --databases vtr-databases &&
     benchmarks/suite/suite_check.py build/one-way --hyperv --databases vtr-databases
   ```

   It does not ask the contract, which passed with the same disk as `vtr-test` (step 5).

Round trips that were none (2026-12-30): with the machine in QEMU, 4 of 7 whole http1
contracts of ASP.NET Core failed in the cases that count round trips to PostgreSQL. The
counting was wrong, not the server. Its 500 queries are 23 KB in one batch. A capture of a
failed call shows QEMU's TCP, which stands for the server's there, sending the first 1460
bytes and waiting for word of them; the machine gave that word with its answer, and the
answer is what is held back. Now the machine acknowledges at once while a case holds its
answers (`quickack`, `machine/wire.py`). Three more things were in the count:

- A delay that ended while the server still asked took the card's queue away and what lay
  in it, 3 to 5 segments in each of four runs. The queue now stays for the whole contract.
- The trips were a call's time divided by the 0.4 s that answers were held. So a commit
  that took 0.48 s was one, and Tokio had 7 where 2 are allowed on a busy computer, 0 of
  12 afterwards. Now they are counted by the order of messages (`trips.py`): what a server
  asks with an answer in its hands is a trip more. Time decides nothing. Tokio stopped for
  3 s nine times while it was counted passes. `quickack` stays: without it a server's TCP
  itself sends the rest of a request after the first answer.
- vtr alone in the case failed 12 of 12: after 30 rounds in a row not every connection had
  every statement prepared. Now PostgreSQL's log says when each has (`warmed.py`). Tokio
  passed alone before too (3 of 3).

With the new count, whole http1 contracts in QEMU pass 6 of 6 times with ASP.NET Core, 2
of 2 with Tokio and 2 of 2 with vtr. vtr from before its batches, which does wait for its
first 64 answers, fails there and in WSL with 4 or 5 trips for 500 queries. On Hyper-V, in
`vtr-test`, all 30 runs with the three servers on Windows pass (two parts, five ways).
What only WSL and Linux can tell apart is a server that stands still for more than 0.4 s
between two statements of one batch; in the machine the case names that as the other
cause.

tcpdump missed packets with its own settings, once a trip of `/updates` among them. The
count now fails when either side says that it has more than the capture shows.

## More threads for a machine

With a network channel for each core, vtr's machine of 4 cores on Hyper-V filled the load
tool's three threads first: one of them computed for 94 to 97 % of the time (the lead,
2026-12-31). So `suite_check.py` has `--tool-threads N` and the row `shares-eight`, both
tried with a made-up machine and a made-up load tool only. Proposed for a PC with 16
cores, by counting cores and not by a measurement:

- 4 processors: `--tool-threads 8`. 4 cores are then left for Windows and its network.
- 8 processors: `--tool-threads 6`. 2 are left. 8 is the most that is accepted, and would
  leave Windows none.

The two processors that a check keeps for the databases are not counted: `cached-queries`
asks none. The machine's processors are counted, not bound: Hyper-V puts them where it
likes, on the load tool's cores too.

What is not known:

- Whether 6 threads fill 8 processors. When they do not, the page says so with the rate,
  and only a second computer for the load tool helps.
- Whether Windows' own processor time for the network then becomes the limit.

## The tool stood still

On Windows, for 15 to 18 ms at the start or end of the measured time: there it asked for a
list of all processes and one of all threads, on the processor that makes the load. What
falls due in 16 ms is 1.6 % of a run of 1 s, so its P99 is among it. Ten runs of 1 s each
on 2026-12-30, vtr's `GET /me` at 12,000 a second on one processor, with other work on the
computer:

| The tool | Runs with a request over 5 ms late | The latest | P99 |
|---|---|---|---|
| as it was, on one processor | 10 of 10 | 15.5 to 16.5 ms | 8.29 to 10.09 ms |
| as it was, on two | 2 of 10 | 0.7 to 10.6 ms | 0.77 to 6.65 ms |
| that looks for processes before a run and after it | 0 of 10 | 1.4 to 1.8 ms | 1.06 to 2.92 ms |

So a P99 of a short run on Windows from before that day is the tool's. A run of 10 s had
it once as well: its P99 was 1.07 to 2.18 ms before. On Linux, where a look reads `/proc`,
the same runs had 13 to 24 requests over 1 ms late and none over 5 ms (the latest 2.9 ms),
too few to reach P99.

A run without `--result` stood still for 21 to 34 ms more, once at its first look: the
program measured the pace of the processor's clock there, by a sleep of 20 ms. It does so
at its start now. With `--result`, as the suite asks it, that was before the runs.

The threads are still found at each look, from the server's processes alone
(`NtGetNextThread`), which takes 0.3 ms of a processor for 103 of them. A process of the
server that began or ended in the run is found after it, and then the run has no share of
the CPU, and says why. So has one in which Windows did not tell this program all of the
server's work.

**What the tool says of itself.** A coroutine in each thread that makes the load wants to
be woken every millisecond. What it was late counts from 2 ms on, also when all
connections were busy, which `tool_late` does not see. In 18 ordinary runs of 1 s on a
busy PC, without a rate and at 1,000 and 12,000 a second, this was 0 to 0.75 % of the
time. From 1 % on, and when the longest is over half of the P99, the report says so, and
the suite's pages have the doubt "the tool stood still".

**A time that is mostly the tool's own.** The doubt "the tool was late" (over a tenth of a
time) stood on 92 of 97 runs and told nobody anything: in 90 runs of the repaired tool on
that PC the median of its own P99 was 1.0 ms and that of the whole P99 1.7 ms, and in 49
of them its own was over half. Now each P50, P90 and P99 of which that is so has a `<`
before it, and no page tells two servers apart by it.

- [ ] A run of the tool against a server that does nothing, at the beginning of each
      measurement, as its floor beside the numbers.
- [ ] Fewer of the tool's own microseconds.

**Not all long answers are the tool's.** With the repaired tool 2 of 10 runs, and then 3
of 20, had a P99 over 5 ms, mostly without a late request. It was not the last change of
the tool: by turns with the version before it, on a PC at a load of 7 to 11, 2 of 20 runs
had one with the new version and 5 of 20 with the old. Whether the server, the databases
in WSL or another program makes them is not known; a quiet PC would tell first whether
they come at all.

**`databases_test` failed once,** in `check.py done` on 2026-12-30, in the case of a port
that a machine needs: right after the test had closed its port 44795, `refuse_taken()`
found it taken, and `ss` named no program that listens there. After it the case passed 60
of 60 alone, 13 of 13 in the whole test, and 184 of 184 beside five tests of the load
tool. The cause was seen later that day: the test took a port that was free at 127.0.0.2
and then needed it at 127.0.0.1 too, where the suite's own check had left 21,543
connections in TIME_WAIT. 10 of 24 runs failed so, and in the four that were looked at `ss`
showed one at that port. The test takes its port from below that range now: 0 of 24.

## A statement's first use

`POST /orders` on a connection that has not seen the shop's statements yet, counted on the
wire to PostgreSQL 16 (2026-12-30; a connection is open already):

| Server | Round trips at first | Later | What it sends at first |
|---|---|---|---|
| vtr | 2 | 2 | Parse, Describe, Bind, Execute and Sync of all statements in one flight |
| ASP.NET Core, Npgsql 11.0.0 | 2 | 2 | BEGIN and the same of both statements in one flight |
| Tokio, tokio-postgres 0.7.19 | 3 | 2 | Parse, Describe and Sync, and waits; then the rest |

The two others' source agrees: `WriteExecute` in Npgsql's `NpgsqlCommand.cs` writes Parse
for what is being prepared, with Bind and Execute behind it; `prepare` in tokio-postgres'
`prepare.rs` awaits ParseComplete and the columns.

vtr's shop took 5, and that was no wait for a Parse. The pool lent its last connection to
no transaction while it could open another, so the first transaction of a core waited
three round trips for a second sign-in, beside a connection with nothing to do. It takes
that one now.

## An open case of a batch

A server or pooler that gives no key for cancel requests: 500 long statements whose caller
has left keep their connection, since the line closes only when an answer came or a cancel
request has ended. The made-up server always gives a key, so no test can show it yet.

## Why the batches have their order

ASP.NET Core comes first of the servers: its clients are proven, so what fails then is the
contract. Tokio's is a second look at the same. Their page tries the tool, the contract
and the search for a share of the CPU before vtr's clients rest on them.

The order was proposed on 2026-12-28, after the owner's words on HTTPS, HTTP/2 and HTTP/3,
and accepted by the lead that day. The batches' numbers stay as they are, since other
texts name them. In batch 1 the tool learns HTTPS, HTTP/2 and HTTP/3, in this order,
before its result file, `compare` and its Windows build. In batch 2 ASP.NET Core and Tokio
have all of them from the start, where their platform does. vtr's HTTP/2 and HTTP/3 (batch
8) come before the profiles (batch 6), and with them batch 7, which changes the same
files. The alternative was profiles first: they would help to make HTTP/1.1 faster while
the suite could not yet compare what most people's browsers speak.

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