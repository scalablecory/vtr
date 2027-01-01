# The shop on vtr

The server that [the contract](../../contract.md) describes, on every processor that it is
given, over HTTP/1.1 and HTTP/2, plain and by TLS, and over HTTP/3. It also has the seven
of [TechEmpower's tests](../../techempower.md). On Linux and on Windows it passes both
parts of `conformance.py` over each of them. Not done yet: a measurement.

```sh
shop --listen 127.0.0.1:8080 --postgres 127.0.0.1:5432 --memcached 127.0.0.1:11211 \
     --listen-tls 127.0.0.1:8443 --certificate fullchain.pem --key privkey.pem \
     --listen-h2c 127.0.0.1:8081
```

The rows that `/cached-queries` has read are kept once for all cores, 10,000 at most. That
cache is the program's own, in `cached.hpp`: vtr has no library for it yet
(decision 0291), and the other two servers use one.

Each core has its own clients, its share of the 100 connections to PostgreSQL (one at
least, so more than 100 processors open more), a connection to memcached and one password
at a time to check. They share nothing else, but for the counters and those rows: a
session lies in memcached and PostgreSQL, so a customer may come in on one core and leave
on another. This is vtr's choice, and it has a price. An order waits for a connection of
its own core, and a login for its own core's turn, also while another core has one free;
the other two share both over all threads. Where that costs time, P99 shows it.

Read `calls.hpp` first: what each call takes and gives stands in its signature, and the
table of all calls is at the end of the file.

| File | What it has |
|---|---|
| `calls.hpp` | the eight calls, the counters, the table |
| `models.hpp` | what the shop is asked and what it answers, as JSON |
| `answers.hpp` | the one form in which the shop says no |
| `sessions.hpp` | tokens, and the filter that finds out who asks |
| `store.hpp` | the statements for PostgreSQL |
| `techempower.hpp` | the seven tests of TechEmpower, with their statements |
| `cached.hpp` | the rows that `/cached-queries` keeps in memory |
| `in_arena.hpp` | lists, texts and tasks that run at the same time, in a request's arena |
| `services.hpp` | the database, the cache and the passwords that a call works with, for each core |
| `tally.hpp`, `tally_in_image.hpp` | what all cores have counted together, and the same for an image, whose cores cannot wake each other's programs |
| `shop.hpp`, `settings.hpp` | the server at its addresses, one to three, and the words that say which |
| `main.cpp`, `enough_connections.hpp` | the program for Linux and Windows |
| `counted_ring.cpp` | what makes `shop_counted` of it on Linux, whose rings count their system calls and operations for `../../suite_trace.py --count-operations` |
| `image_shop.hpp` | the program without an operating system, but for what differs between machines |
| `counted_board.hpp` | a board that counts how often each core's loop goes round and sleeps |
| `image.cpp`, `image.py` | the same for a PC with an Intel network card, and what starts it in QEMU |
| `image_hyperv.cpp`, `hyperv.cmake` | the same as a virtual machine of Hyper-V, which `../../on_hyperv.py` starts |
| `beside_the_image.py` | a network without rights, in which a test or a load tool reaches the image |

## Without an operating system

`shop_uefi` is the same shop as an image that boots by UEFI, on every processor core of a
PC with an Intel network card. `image.py` takes the words of the shop on Linux, writes
them into a copy of the image and starts that in QEMU, with one core or as many as
`--cores N` says, and 1,024 MB of memory or what `--memory MB` says. A thousand HTTP/3
connections that come at once take some 180 MB:

```sh
tools/check.py build -p kvm-x86_64 shop_uefi
benchmarks/suite/servers/vtr/beside_the_image.py COMMAND...   # which starts image.py
```

QEMU's own network lets one connection wait at a port, so whatever sends load starts
through `beside_the_image.py`. An image has none of the standard library's containers yet.
So the shop keeps a request's lists in its arena, and the rows of `/cached-queries` in
arrays.

`shop_hyperv` is the same on Hyper-V, with its network adapter and its time.
`../../suite_check.py --hyperv` starts it. `shop_hyperv_qemu` boots it on the bus that
QEMU has of Hyper-V, where both are missing: it shows that the image reads its words and
says why it ends.

Both call PostgreSQL and memcached themselves, over the image's own TCP, at the addresses
of `--postgres` and `--memcached`. With `--end-at ADDRESS:PORT` the first connection to
that port, whoever makes it, ends the machine: nobody can send it a signal.

There is no system to ask how much an image computes, so its `/counters` say how long each
core was busy (`net::watched_board`). They also have how many connections each core has,
how often its loop went round and slept, its interrupts and its frames (`machine` in
`../../contract.md`). Beside the busy time, what Linux counted for the vCPU's thread
under KVM, for 5 s each on a shared computer (2026-12-29, core 0 of 4, which has the
network card; `/plaintext`):

| Requests a second | The image says | Linux: computed | and stood in line for a processor |
|---|---|---|---|
| none | 0.1 % | 0.4 % | 0.1 % |
| 1,969 | 19.5 % | 33.0 % | 0.8 % |
| 10,033 | 82.8 % | 87.8 % | 0.3 % |
| 14,375, all that it could | 98.2 % | 87.0 % | 0.9 % |

So at low load the host computes more for the machine than the machine sees, and at full
load the machine counts as busy some time in which its thread waited in QEMU. With one
core, whose thread other programs kept from its processor for 41 % of the time, the
image said 100.0 % and Linux 57.2 %.

On Hyper-V, beside its counters of the machine's one virtual processor (2026-12-30,
HTTP/1.1 with 128 connections, on a computer in use). A round is 20 runs of 2 s, and each
number is a round's mean, from the lowest to the highest of them:

| Requests a second | Rounds | The image says | Hyper-V: total | of it the machine's own work |
|---|---|---|---|---|
| 40,000 `json` | 4 | 18.1 to 19.5 % | 25.5 to 27.9 % | 15.4 to 16.8 % |
| 40,000 `cached-queries` of 35 rows | 2 | 36.2 % | 42.3 to 42.4 % | 32.0 % |
| 72,000 `cached-queries` of 35 rows | 3 | 60.8 to 65.3 % | 63.7 to 67.7 % | 54.3 to 58.5 % |

The rest is the hypervisor's work for it, of which the image sees a part. It said 2 to 8
points too little, and less so at the higher rate. A full machine was not compared over a
round: in one warm-up of 8 s it said 89.6 %, and Hyper-V some 91 %.

`shop_image_qemu` starts the image, plays PostgreSQL's side and ends it by a call, and
`tally_in_image_test` tries the counters of all cores.

`shop_test` is the shop's twin: the whole server on a made-up network, with a made-up
database and cache. Its cores take turns on one thread, so it does not show a race between
them. For that the program was built with ThreadSanitizer (`-p linux-tsan`) and answered
all calls at once on 8 processors, 48 clients for 40 s, and then `conformance.py`: no
report. With a race planted in it, a counter that all cores wrote without a guard, there
was one. The same later for `/cached-queries`, 95,800 answers over HTTP/1.1: no report,
and 209 without the guard of its rows. HTTP/2 has not been tried so.

## Beside the other two

Lines of source, without empty ones and those that hold a comment alone:

| What | vtr | ASP.NET Core | Tokio |
|---|---|---|---|
| Calls, and the form of a refusal | 114 | 82 | 199 |
| Models | 134 | 31 | 138 |
| Sessions | 115 | 117 | 104 |
| PostgreSQL | 173 | 210 | 442 |
| Start, server, cache, passwords | 239 | 165 | 493 |
| The counters of all cores | 85 | none | none |
| Lists and texts in a request's arena | 49 | none | none |
| All | 909 | 605 | 1,376 |

What serves TechEmpower's calls (`cached.hpp` is part of it here), what an image alone
needs, and Tokio's file for HTTP/3 are not counted. The five calls without `/fortunes` and
`/cached-queries` take 110 lines here and 162 on Tokio. The sums still do not compare like
with like: the other two's counters for the clients are their own code. The rows for the
calls and the models have the same work in all three.

## Where vtr made this shop write more

Each is a gap of a library, to be closed there.

| What a visitor would stumble over | Lines here | ASP.NET Core | Tokio |
|---|---|---|---|
| A core cannot read what another has counted, so the counters of all are asked for by letters (`tally.hpp`) | 85 | none, all threads share one pool | none, all threads share one pool |
| An image has no `std::vector` and no `std::string`, so a request's lists, joined texts and tasks at the same time have helpers of the shop's own (`in_arena.hpp`) | 49 | none | none |
| The command line is read by hand: options, their texts, a number | 43 | its configuration | 23, `clap`, with a help text |
| A moment as JSON: `timebase` writes no `T` and `Z`, and `utc_time` is no JSON member | 9, and `at()` at four places | `DateTime` is one | `DateTime` is one |
| A whole number with bounds in a path or a query (`whole`) | 14 | a check in each call | a type of its own too |
| Each model says that it is JSON | 14 | 12, in one list | 16 |
| Random bytes and the time: a call cannot ask for them, so `services` keeps both. The clock's type is the TLS library's, `tls::clock_ref` | 2, and an `if` and a `raise` at each draw | a static call | a static call |
| A call that waits lies in the request's arena, and has to name a `web::arena&` for that, also where it does nothing else with it: `logout`, `my_orders` | 2 arguments | none, it lies on the heap | none, it lies on the heap |
| `arena.copy` gives nothing when memory is out, so each use has an `if` and a `raise` | 3 places | no such thing | no such thing |
| A token out of `Authorization: Bearer ...`, whose first word may have any case | 4 | 4 | 10 |
| `co_return {.token = ...}` does not compile in a task: the type's name must stand there | a word at each | `new(...)` | the name too |
| A text of several fields for the cache is put together and taken apart by hand (`kept`) | 25 | 7 | 12 |

## Where vtr needs less

| What | Lines here | ASP.NET Core | Tokio |
|---|---|---|---|
| Placing an order, with its statements | 57 | 75 | 105 |
| Finding out who asks, for the calls that need it (`who_asks`) | 21 | 37, a scheme and claims | a type that is taken out of the request |
| Rows into structs | none, by the members' names | by hand, column by column | by hand, column by column |
| Statements prepared, connections made again, a cache that is away | none | settings, and a `try` for the cache | the shop's own code |
