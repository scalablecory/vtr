# Phase 16: the detail of its long items

From [the plan](../phase-16-performance-loop.md).

## What a longer stall costs

A server of 3,000 connections at 2,000 requests a second that was stopped for 0.5 s lost
no datagram: 1.4 MiB waited, and were gone 50 ms later. Stopped for 2 s, 4 MiB were full
with some 3,800 datagrams. Each connection had one request under way, so 3,000 datagrams
at most were new and the others were repeats, which clients send at each probe timeout.
The kernel dropped 1,379 datagrams during the stall and 1,012 in the 70 ms after it, while
the server worked through what it had; 170 ms after the stall nothing waited. The server
was then idle, and the clients whose requests were lost waited for their next probe, 2 s
and more. That fits one earlier run of ten, which answered 1,259 requests a second (5,283
datagrams dropped) without a stall made on purpose; it did not come again, so its cause is
not shown.

## The shop's image with 10,000 connections by HTTP/2

The image with one core, `browse`, one request at a time on each connection, 12 s, one run
each on 2026-12-29. The computer was in use, so only large differences say something:

| Way | Connections | Hyper-V, requests/s | KVM, requests/s |
|---|---|---|---|
| HTTP/1.1 | 10,000 | 14,053 | 4,601 |
| HTTPS (HTTP/1.1) | 10,000 | | 3,609 |
| h2c | 10,000 | | 2,131 |
| h2 | 10,000 | 2,430 | 2,788 |
| h2 | 1,000 | | 4,230 |
| h2 | 32 | 11,000 | 3,954 |

It is not the handshakes: the load tool makes all connections before the time that counts
begins, for each way, and none was made in it (`new_connections` 0 on Hyper-V by HTTP/1.1
and by h2). It is not TLS alone, since h2c is as slow. The databases computed for 20 % of
their time by h2 on Hyper-V, and for 98 % by HTTP/1.1, so the machine is what is full.

The server's own code is not what grows. The same shop as a Linux program on one processor
(2026-12-30, `browse`, 10 s, user space alone, three runs each by turns on a computer in
use), before and after http2's connection looked only at the places that streams are in:

| h2 connections | Instructions a request, before | After | Cache misses a request, before | After |
|---|---|---|---|---|
| 32 | 100,158 to 101,209 | 87,804 to 90,987 | 3,310 to 3,566 | 2,392 to 2,570 |
| 1,000 | 92,628 to 101,634 | 89,727 to 92,308 | 2,349 to 2,716 | 1,492 to 1,647 |
| 10,000 | 96,414 to 108,575 | 92,996 to 99,185 | 2,417 to 2,650 | 1,582 to 2,224 |

With 10,000 connections the instructions before and after overlap; the cache misses do
not.

HTTPS with HTTP/1.1, whose code did not change, took 72,882 to 82,821 in six runs, without
a rise from 32 to 10,000. The kernel's TCP is not in these counts, and the image's own is
not either. netstack alone, a pure ACK to a connection drawn at random, takes 101 ns with
10 connections, 125 with 1,000 and 249 with 10,000: memory, and no search. Its walks over
all connections are for `stats()`, a lost address, a changed path MTU and the end;
`stats()` takes 0.31 ms with 10,000.

What was left was the machine's memory. The image's own profile showed it on Hyper-V: RAM
between 3 and 4 GiB was uncached, and a load there took 89 ns. Since the repair h2 with
10,000 connections does 18,806 to 19,027 requests a second there ([the
runs](phase-12r-details.md#10000-connections-by-h2-on-hyper-v)). The table above is from
before it, and its row of 32 connections has not been measured again.

## One standstill of 0.2 s

Seen once, on 2026-12-29: the image with one core on Hyper-V, `me` by HTTP/1.1 over 32
connections, at the rate for 25 % of the core. Of 15,824 requests 3,644 ended after the
second that counts, and the longest took 232 ms. Their times are spread evenly from 120 to
230 ms: all 32 connections stood still together, once, near the end, and what had piled up
was then answered at some 30,000 a second. The load tool was late by 22 ms at most, so it
was not the tool. The cause is not known.

Five more runs, with counters in the image and in the joiner, did not show it again. No
call to memcached waited over 100 ms, no retransmission timer ran out, and the network
card dropped nothing. In two of the five there were late answers of another kind, up to
102 and 39 ms, and there the load tool itself was late, by up to 90 and 30 ms: it had one
processor. The counters are on the branch `standstill-search` (2ce824f58), which is not
for main: `standstill.hpp` in the image and `Standstill.cs` in the joiner say what
each connection had under way when a call waits for over 100 ms.

The same five runs show segments that the image sent to Windows twice: 169, 197, 137, 3
and 299 of some 620,000 to 1,030,000. In the runs whose bytes were compared, the first and
the fourth, Windows received both copies, so the first was not lost. Under KVM it was 0 of
175,470. That they came out of order between the image's ring and Windows' TCP is a
reading, and not proven: Windows counts 0 out of order, and the driver has one ring that
keeps the order. It does not go with the rate: the run with 3 answered 32,452 requests a
second at most, that with 137 answered 43,486.

## What is left of an HTTP/3 request

What is left of a request is flat. Its largest parts in user code, of some 37,900
instructions under callgrind before the two changes that are done above the item: QPACK's
encoder 3,900 (1,300 of them gone), a field's text 1,600, QUIC's stream frames 1,200,
GHASH 1,100, the GCM tag 1,000, HTTP/3's response head 900, AES 800, `connection::send`
800, the driver 750, Huffman decoding 700.

- [ ] The claim on a request's record in `http3::server_connection` is a type, which gives it
  back once and can't be used after. Today a comment says who may touch the record of a
  request that is gone, and a reader found a use after free there. (HTTP/3's flush
  self-review, 2027-01-01.)

## An answer beside an unread upload

On the native TCP stack one direction of a connection stands still, for minutes, while the
other direction's window is shut: a server that answers while it leaves a long upload
unread. Found on 2026-12-31 by `http`'s random test of rooms over that stack, and seen
again with two bare streams in the simulator: 2 ms of latency, nothing lost, windows of 8
KiB. A writes 26,000 bytes to B, which reads nothing for a while; B writes 18,000 bytes to
A, 300 each second, and A reads at once. A should have them all at 59.0 s:

| B reads nothing for | A has all at |
|---|---|
| 10 s | 59.0 s |
| 60 s | 77.0 s |
| 600 s | 481.2 s |

Done on 2027-01-01: A has them at 59.0 s in all three rows. The cause was counted first: B
dropped 31, 45 and 65 segments, among them 19, 28 and 45 ACKs of new data, and each of
these stood exactly one past the shut window, behind A's probe. Linux's TCP drops such a
segment too and sends none, so as the sender ours stalled against Linux as well, and a
reset sent then never arrived; lwIP sends such ACKs. Both sides changed: an ACK and a
reset of ours stand at the window's edge, and a receiver whose window is shut takes a bare
ACK one past it, under RFC 5961 5.2 as ever, and nothing else there. The two streams are a
case of `netstack_test`, both roles against Linux are `tcp_with_linux_netns`, and the
uploads of `http_rooms_random_test` over this stack go over the window again.

## The shop's memcached

`memcached`: a `put` for a key that cannot be there yet. The shop's sign-in asks for a key
that it has just drawn, so that it may fill it: one command too many.

An experiment: a second connection to memcached for each core of vtr's shop.

| Server | Connections to memcached | Requests at a time on one |
|---|---|---|
| vtr | one for each core | all of the core's, one behind the other |
| Tokio, ASP.NET Core | a pool, up to 1,000 | one |

One connection means few packets and little work for the kernel. But a lost segment holds
back every answer behind it, so all requests of the core stop until it is sent again; in a
pool it stops one. On 2026-12-30, Windows against databases in WSL, 34 of 375 seconds had
segments sent again. That counts the whole computer, so whether any was memcached's is not
known.

First the question whether that happens at all: are segments of this connection sent again
in the same second in which `me` stops, while `/counters`, which asks no database, goes
on? In the one stop of 2.00 s that was seen with 128 connections, `/counters` stood still
too, so that one had another cause. Only if it happens is a second connection measured,
for the length of a stop and for its cost at full load.

## A receive window that grows

**Part of one concept for receiving in every layer, and that comes first:**
[the owner's words and what is to be decided](phase-16-receiving.md).

Each connection of a stack has a receive buffer of the same size, 16 KiB, from one pool
(`stack_config::tcp_rx_buffer`). No connection and no listener can have another one, and
`net-config` does not offer the setting. The shop's few connections to its databases carry
everybody's answers, and the sender of one stood with 16,353 bytes under way, so at a
round trip of 53 to 93 ms it gets some 300 KB a second at most. 64 KiB for all is no
answer: 10,000 connections would take 640 MB.

Wanted: a window that grows while the reader keeps up and the window is what limits the
sender, up to a bound, and goes back when the memory is wanted. The smaller step is a size
for each listener and each connect. First a trial with a larger size for the whole stack,
to see what it is worth.

Going back must not move the right edge of a window that was offered (RFC 9293 3.8.6): the
buffer shrinks by what has been read, or what was offered is first used up. With both
sides' windows taken back at once, each finds the other's ACKs too old and answers them
without end: tried in the simulator, 46,000 ACKs in 20 s and no byte further
(`connection::bare_sequence` says what it rests on).

## What a duplicate ACK is with SACK

With SACK, a duplicate ACK is one that SACKs something new, whatever else it says (RFC
6675 2). Our TCP uses RFC 5681's definition there too: an ACK that says nothing. So three
ACKs that report nothing new start a fast retransmit and halve the window, and one that
SACKs new data beside another window, data or a new acknowledgment is not counted. A probe
shows it; no real run has shown harm by it.

RFC 6675's definition is built on the branch `tcp-duplicate-ack`, with tests, documents
and matrix rows. It is not for main, since a download over a lossy line gets slower. A
simulated megabyte, 20 ms each way, the mean seconds of the same 1,000 seeds (2026-12-30):

| What counts as a duplicate ACK with SACK | 1 % lost | 3 % | 10 % |
|---|---|---|---|
| RFC 5681's definition (main) | 2.56 | 6.35 | 34.55 |
| RFC 6675's | 2.71 | 6.87 | 35.89 |
| RFC 6675's, but none that acknowledges new data | 2.56 | 6.39 | 34.50 |
| RFC 6675's, with a larger flight to halve (76b107e5a) | 2.59 | 6.53 | 36.05 |

So the ACKs that acknowledge new data and SACK more at once are what costs. The number of
recoveries is the same, 5.4 and 5.5 at 1 %. A part of the cause is that `flight_at_dup_`
is read at the first duplicate, here before that ACK lets new data out, and half of it is
the new window. Counting that data brings back most of the loss at 1 % and some two thirds
at 3 %. The rest is not explained. Not looked at: that such an ACK can start recovery
itself, before its new data has gone, and that it counts towards limited transmit.

Done when RFC 6675's definition holds and the times at 1 and 3 % are no longer than main's
over the same seeds. The test program is `examples/tcp_loss.cpp` with 1,000 seeds, from
100,001 on. Seven mutation entries for it have still to be written into the spec.

## `stack::poll()` in turns of a millisecond

Built on 2026-12-29 (ef64c8027) and taken out on 2026-12-30: it did not cure what it was
made for, the requests lost with 10,000 connections by h2 on Hyper-V. One `poll()` resumed
64 at most, and none after the first millisecond; an accept loop gave way as well.

- **What it is good for:** a bound on how long the network card stays unread. With 10,000
  clients in line an accept loop takes 33 to 39 ms at a time without it.
- **What it costs:** with 10,000 connections by h2, three runs each by turns, 1,642
  against 1,915 requests a second on Hyper-V and 3,342 against 3,939 under KVM, on the
  mean. An idle poll takes 85.1 instructions in place of 84.1, and `hello_web` for
  kvm-x86_64 has 368 bytes of code more.
- **What it did not change:** frames lost at the tap under KVM were 20,549, 17,585 and
  34,527 without it, and 22,398, 34,264 and 21,120 with it. On Hyper-V two of three runs
  lost requests with it, and three of three without it.

Why it costs so much is not known. A program that must read its card in time can take it
up again; the commit has the code, its seven tests and six mutants.

## Who else lets everybody go on at once

By reading, and by the trial image's counts with 10,000 connections:

| Who | Bound | |
|---|---|---|
| `stack::poll()` and `accept()` | none | 33 to 39 ms for an accept loop |
| netstack's TCP timers due at once | none | 17 to 20 ms for some 82 due, on a computer in use; not shown alone |
| Output that waited for the card | none | each one that still finds no room is cheap |
| The executor's queue | 64, not by time | 16 to 25 ms seen in one pass |
| The executor's timers | none | what is due only goes into the queue |
| Semaphore, event, mailbox | the queue's 64 | they post, and resume nobody themselves |
| `postgres` and `memcached` after an answer | the queue's 64 | they set events |
| io_uring, IOCP, RIO | none | the kernel reads the card there |

The executor's pass by time as well as by count costs a clock read for some resumptions,
and it is not shown yet that a program needs it.

## One UDP socket for 10,000 connections

One UDP socket is too few for a closed loop of 10,000 HTTP/3 connections. In 12 s
41 requests had no answer and 698 connections waited over 3 s once, with
`connection_storage` 40 and 637: the kernel dropped the datagrams, whose socket
buffer has at most 4 MB there, and a client's repeats come at doubling distances.
Neither side stood still. Over two sockets of the same server all were answered,
the slowest in 756 ms (49,614 and 70,360 requests/s), and with 2,500 connections
nothing was dropped. A socket for each core is the repair on several cores; a
server on one core has it still. The driver empties the socket now while it works,
up to 256 datagrams a time; the closed loop has not been measured since.
Left: a larger socket buffer where the system allows it, and GRO.

## A datagram that the card refuses

When a card has no room for a frame, TCP hears of it and tries again a millisecond later.
UDP says `no_buffer_space`, and `room_to_send()` before. Until 2027-01-01 it told the
sender "sent", on one core as well, and QUIC found out by its timers. On several cores of
an image without an operating system the rings to core 0, which has the card, refuse
frames as a card does.

Frames lost there, all of them answers, with 2,000 clients who call the shop's image on 4
cores at once over HTTP/3 (`/plaintext`, 3 s, KVM, QEMU's Intel card; a computer in use,
2026-12-30, so these are counts and not speeds):

| Room on the way out, frames | Who goes first | Runs | Lost | P99 |
|---|---|---|---|---|
| 256 for all cores | core 0's own, always | 2 | 11,400 to 12,000 | 3 to 3.8 s |
| 256 for all | in turns | 2 or more | 13,400 to 15,800 | not noted |
| 256 for all, UDP told `no_buffer_space` | in turns | 2 or more | 13,788 to 15,177 | 1.7 to 2.4 s |
| 1,024 for all | in turns | 2 or more | 3,055 to 4,788 | not noted |
| 2,048 for all | in turns | 3 | 0 | 0.75 to 0.77 s |
| 512 for each other core | in turns, core 0 first at a full card | 3 | 130 to 569 | 0.64 to 0.89 s |
| 1,024 for each other core (built until 2027-01-01) | the same | 3 | 0 | 0.48 to 0.64 s |

With `browse` in place of `/plaintext` it was 550 with 2,048 for all (1 run), 0 and 771
with 512 for each, and 0 twice with 1,024 for each.

So room is what helps, and to tell the sender does not: QUIC's driver heard the "no" only
after `connection::send` had made the datagram and noted it as sent. Now it asks for room
first, and makes nothing while there is none. The same crowd then (2027-01-01, a computer
in use; the tool's threads had too few processors, so the times say nothing):

| Room on the way out, frames | Runs | Lost |
|---|---|---|
| 1,024 for each other core | 1 | 0 |
| 256 for each other core (what is built) | 4 | 0 |
| 256 for all | 3 | 105 to 138 |

In one ring for all, another core can take the place between the question and the send. So
each core keeps a ring of its own, of 0.4 MB and not 1.6.

## Core 0 of an image on several cores

The owner, 2026-12-31: "After the benchmark, next steps is vtr hyper-v multicore using all
cores evenly, and the new richer flush semantics. Ensure the flush semantics you use are
documented along the way." The flush levels are "Writes in the largest packets, and in
batches" below.

The design for Hyper-V is decision 0292, proposed: a channel of the card for each core. A
probe image asked the host first: it gives as many channels as there are cores, spreads
UDP by its ports, and has a processor of its own for each channel. Core 0's time goes into
the interrupts that wake the other cores, not into copies. The steps are in phase 13g.

The shop's image on 4 cores, `browse` over HTTP/3 with 2,000 connections, 5 s, KVM and
QEMU's Intel card (one run on a computer in use, 2026-12-30): core 0 was busy for 88.5 % of
the time, the others for 7.7, 7.9 and 7.5 %. Core 0 has the card, so it copies every frame
of the others in and out, beside its own quarter of the clients. Which of that takes the
time is not known; a trace of the image on several cores is to show it first. A queue of
the card for each core would take the frames from core 0 (decision 0289, Consequences).

`/plaintext` with 10,000 connections at once, 12 s, 4,096 MB of memory, one run each on
the same day: all were served, but slowly.

| Cores | Requests a second | P50 | P90 | P99 | Longest | Busy, each core |
|---|---|---|---|---|---|---|
| 4 | 9,794 | 579 ms | 2.07 s | 8.02 s | 24.1 s | 63.9, 16.8, 16.4, 16.6 % |
| 1 | 9,225 | 461 ms | 2.53 s | 11.2 s | 24.0 s | 71.6 % |

The shares are over the run and the 13 s after it in which the last answers came. With 100
connections right after, 2 s: 95.4, 6.7, 6.8 and 5.8 % on 4 cores, 97.1 % on 1. The load
tool shared the 8 processors and waited for one for 23 % (4 cores) and 53 % (1 core) of
its time.

The same limit with other protocols (KVM and QEMU's Intel card, 128 connections, 35 rows of
`/cached-queries`, 2026-12-30, the computer in use): at full load the 4 cores were busy for
at most a third of their time, core 0 all of it. So 50 and 75 % of 4 processors are not
reached, whatever the way:

| Way | At most, of 4 processors | Requests a second then |
|---|---|---|
| HTTP/1.1 | 34.0 % | 7,599 |
| HTTPS | 33.5 % | 7,964 |
| h2c | 28.7 % | 4,670 |
| HTTP/2 | 33.8 % | 7,523 |
| HTTP/3 | 32.6 % | 11,735 |

By HTTP/1.1 `/plaintext`, one row and 35 rows gave 5,600 to 8,700 requests a second, so it
is not what the shop computes for a request. HTTP/3's row is from the load tool on Linux,
the others from the one on Windows.

On Hyper-V, with 4 processors and `/cached-queries` of 35 rows (2026-12-31, 1e9ff46a5), no
way reached 75 %, and HTTP/3 alone reached 50 %:

| Way | At most, of 4 processors | Core 0 | Load tool | Windows' busiest processor, for devices | Requests a second then |
|---|---|---|---|---|---|
| HTTP/1.1 | 41.1 % | 91.4 % | 60.5 % | 53.6 % | 115,779 |
| HTTPS | 48.6 % | 93.0 % | 70.1 % | 43.8 % | 112,416 |
| h2c | 42.9 % | 87.2 % | 62.1 % | 66.5 % | 108,349 |
| HTTP/2 | 43.0 % | 94.1 % | 65.5 % | 61.6 % | 101,302 |
| HTTP/3 | 54.8 % | 90.8 % | 89.1 % | 46.9 % | 116,511 |

By h2c nobody was full, and the first try by HTTP/1.1 was so too (41.4, 82.6, 60.6 and
76.5 %). Where the requests waited is not known. That it is the same question as core 0's
under KVM is expected and not shown. The same row by h2c had done more a few minutes
before, with 512 connections: 140,064 a second at 53.6 %, core 0 at 91.7 %.

## The tests with a database

The tests with a database: `/db`, `/queries` (1 to 500 rows, a query for each),
    `/updates`, `/fortunes` (sorted and escaped by the server, UTF-8) and
    `/cached-queries`.
- They use phase 12r's client for PostgreSQL. The tests spell out their rules on
  pipelining.

## A sent frame wakes core 0

On every core of a machine core 0 looks each millisecond whether the others' waiting
frames have places in the card again. An e1000e or igb card would need a vector for its
send queue to wake it; Hyper-V's adapter wakes it already. In a model, with 256 places,
core 0 asleep and nothing received, 92 % of a cable of 2.5 gigabit are used and 28 % of
one of 10; with one frame received for each 2 to 64 sent, 99 to 100 % (2026-12-30).

In QEMU the gain does not show: the shop's image on 4 cores sent 18,000 frames a second at
most, by HTTP/3 with one answer in each, a tenth of what the limit lets through.

## Writes in the largest packets, and in batches

The owner, 2026-12-31, on Hyper-V's network being full at about 95,000 small packets a
second: "Yes, one optimization step taken needs to be coalescing to maximally sized packets
and making use of any batching when we write (while allowing fine-grained flush control when
it is desired for latency/timing purposes)".

Claude's reading, as three parts, each measured before and after with the suite:

- **Largest packets.** What a connection has to send within one pass of the loop goes out as
  one: several HTTP/2 or HTTP/3 answers in one TLS record, segment or datagram up to the
  largest size, a head together with its body, and segmentation offload (TCP, and UDP for
  QUIC) where the device or kernel has it.
- **Batches.** What several connections send in one pass goes to the device or kernel with
  one notification or call: virtio, NetVSC, io_uring, RIO, IOCP. This part is the one for the
  row that filled Hyper-V's network: there each of 128 connections has one answer out at a
  time, so two answers never share a packet, and only the batch can help. Whether it does is
  not known: the switch may still cost the same for each packet. Measured on 2026-12-30:
  65,000 exits a second at 95,000 packets, one for each answer, with the one processor of
  Windows that takes them full.
- **Flush control**, below.

The owner on flush control, 2026-12-31: "Flush control: none,write,flush,close. None=the
layer decides whatever is optimal, Just flush this layer (eg to TLS), Flush (eg to wire),
Shutdoen (flush to wire and close this end of the stream)". Then: "None means that the
caller isn't done. It's a promise that the caller will eventually flush. I like it. That is a
conceptual intuition. We need a better name than none."

Then, against Claude's proposal that a flush may wait for the end of the loop's pass: "Well, I
think flush can't lie. If it's import timing wise that my H2 stream writes a packet
immediately without coalescing, I want that flexibility. The H2 layer itself should be in
charge: if the user doesn't flush, it flushes on maximally coalesced packets and in big
batches, and finally when it has no more callers waiting with bytes."

Asked whether a stream may end without a flush being forced: "Yes, ending a response with
'more' is perfectly fine. If is possible for every handler to use 'more', and for h2 to write
to TLS with 'more'. If there were always bytes available immediately without any waiting,
then it would effectively stream maximally sized h2 frames, maximally sized TLS frames,
maximally sized packets, in full optimal sized batches. This would need an overloaded server
so it would never become idle."

On the difference between a connection that has run dry and a handler that flushes: "TCP could
write to a network driver with batches and 'more'. It would essentially be allowing the
network driver to do exactly what is optimal for it. Your distinction between me saying
'flush' and wanting it to flush to a packet vs to wire, giving packet providers with available
data a ride on the same i/o. This is very interesting. Maybe this is the distinction between
'write' and 'flush'."

Against Claude's proposal that `write` closes a packet through all layers: "Write allows it to
go to the next layer. That is all."

Claude's reading and proposals; the end without a flush and what `write` means are the
owner's, the rest is not confirmed. They change decision 0027 (`write_option`: none, flush,
flush_and_shutdown_write), so they need a record. The three levels, each by what it says to
the layer that it is given to:

| Level | Says |
|---|---|
| `more` | hold it if you like, I'm not done |
| `write` | don't hold it, pass it to the next layer |
| `flush` | get it to the wire now, through all layers |

- **`flush` waits for nobody:** through every layer and the device's notification before
  anything else is done, and never put off for a batch. What a flush can't pass is the peer's
  flow control and TCP's or QUIC's congestion window; the record says so. Bytes that stood
  before it in the same order go with it.
- **A layer with several callers is in charge** (HTTP/2, HTTP/3, a server over its
  connections): it sends full packets as they fill, in batches, and the rest when none of its
  callers has bytes waiting. So who never flushes there loses nothing. A handler that waits
  for a database has no bytes waiting, and holds nobody up.
- **The promise is between layers:** such a layer tells the one below "more comes" while it
  has callers with bytes, and `write` when it has none. So TLS and TCP need not guess. Who
  writes to a TLS or TCP stream directly is its one caller and gives the promise themselves.
- **The end of a stream is no flush by itself** (confirmed). Each HTTP/2 answer ends its
  stream. If that forced a flush to the wire, no two answers would share a packet. So the end
  is a mark beside the level: `end` alone lets the layer decide, `end` with `flush` goes at
  once.
- **Idle is asked of each connection, not of the server.** On a server that is never idle a
  connection whose own callers have no bytes waiting still sends what it holds.
- **The device is a layer with several callers too:** the connections. TCP writes its packets
  to the driver with `more` while others may have some, and the driver notifies when no
  connection has packets ready or a batch is full: `write` ends there. The batch has a bound,
  so that a busy server doesn't hold the first packet for long.
- **`write` ends at the next layer** (the owner). It ends the holding in the layer that it
  is called on, and sets no boundary below: no record, packet or notification of its own
  is asked for. The next layer judges for itself. It may join these bytes with others that
  come in the same turn, and sends them unasked when it has run dry. So three small writes
  in one turn may leave in one packet, and a lone one still leaves in its own turn.
- Names: `more`, `write`, `flush`; `close()` exists and ends both directions.
- The simulated stream reports one with a single caller that is destroyed, or idle, while it
  holds promised bytes.

What stands already: items 4 and 8 of 12k (segmentation in a production image; one
notification a pass), `UDP_SEGMENT` in 12k, the head with its borrowed body, TLS gathering
into records (12k item 7). Two older conclusions no longer decide this: 12k item 4 (b)
("recommends dropping it"), and "Segmentation for NetVSC" (13g: 2 to 19 % of a core, leave it
out); both were measured on large one-way answers and not on many small ones. The P50 and
P99 at a low rate, with one connection, are part of each result: a gain at full load that
delays a lone answer isn't one.

- [ ] Count first, for each server path (KVM, Hyper-V, Linux, Windows; HTTP/1.1, HTTP/2,
      HTTP/3): packets, notifications or system calls, and bytes, for each answer, at 1, 128
      and 512 connections and with 1 and 16 requests at once on each.
  - [x] In simulation, exactly, as tests: one connection to a `net::machine`, by all three
        versions, and small writes to TCP and TLS. `web_server_units_test` has the numbers
        of today and the goals in one table (0293's step 1).
  - [x] A row of the benchmark suite with one connection, whose P50 is a lone answer's
        time: `one` in `suite_rows.py`. It asks again as soon as it has the answer.
  - [x] The P50 of one connection at 1,000 requests a second, before and after 0293's step
        3, six starts each by turns, on KVM and Hyper-V: no difference shown. The table is
        in 0293 ("What a lone answer pays").
  - [ ] The same on Linux, where step 3 changed TLS alone, and again on all three for
        step 6. Over Hyper-V the load tool's own delay is most of the time, but for
        HTTP/3: a change of a few microseconds needs another way to see it there.
- [x] A decision record for the flush control through all layers (stream, TLS, HTTP,
      driver), in place of 0027: decision 0293, proposed; its steps 1 and 2 are built. A
      reader held it against the owner's words, and `write` was corrected after that.
  - [x] The callers that pass nothing, one by one: they say `io::write` on a stream (what
        `none` did there), and `io::more` on an HTTP response. On a raw QUIC stream they
        were held for good when nothing followed, and now go at the next turn.
  - [ ] `exchange_stream`, the simulated end of `io::stream`, doesn't report bytes that
        were promised by `io::more` and never redeemed; `sim::stream` does. rio's stream
        has no contract suite for the levels: it isn't a `byte_stream`.
  - [x] A TLS stream whose pump was refused a frame ends its transport's output too, which
        may hold bytes of `io::more` (seed 829 of the random test of rooms over TLS, with
        refused frames). The same panic without a refused frame (seed 2933) was the
        simulated stream's fault: a write that was refused since the peer had gone did not
        end the promise before the peer's end had arrived. And a write over TLS that
        waited for room could fail for want of a frame after it had taken bytes: that wait
        needs none now.
  - [ ] A small streamed answer over HTTP/1.1 costs 769 instructions more in a room than
        as text. Where they go is to be counted by function, beside row 3 of
        [the enters page](phase-16-enters.md).
  - [ ] iocp's contract fixture gets a `told` hook with 0293's step 5, so that
        `flush_is_now` and `more_is_held` are asked there too.
  - [ ] A compile-fail test: `| io::end` is refused on a response write.
- [ ] The parts in the order that the counts give (0293's "Steps").
  - [x] Step 3: TCP and TLS hold `more`, and TCP joins the writes of one turn. Its table
        of held bytes is below ("Step 3: which bytes are held, and who lets them go").
  - [x] Step 4's part of io_uring and RIO: `io::flush` is with the kernel, or committed,
        before the call returns, and what waits for nobody goes with `io::write`: answers
        that close, the HTTP/1.1 client's requests, memcached's and PostgreSQL's. The
        counts are in 0293's step list.
  - [x] Step 4's part of HTTP/2, written from
        [its table](phase-16-http2-levels.md): what a handler wrote with `io::more` goes
        when it waits, the connection tells its stream whether more follows, and handlers
        that are ready again at once share packets, over 16 rounds at most
        (`http2_held_test`). After a stop a streamed response has one `write_timeout`
        (`http2_last_words_test`).
    - [x] A streaming handler's `flush()` that says true has given its bytes to the wire.
          It said so when the stream had them with `io::write`, which TCP may keep until
          its turn ends (`http2_flushed_test`; over the native stack, `http2_rooms_test`).
    - [x] A stream is found by its ID, and a free place for one, without a look at each
          open stream, in `connection` and in the server's slots
          (`http2_streams_random_test`). A small answer costs `connection` 3,145
          instructions alone (3,164 before), 2,895 with 100 at once (4,708) and 3,171
          beside 99 that wait (6,842).
    - [x] The server's loop no longer goes over each open stream at every turn: for its
          window, its buffers, its room and its deadline it has lists of who waits. 200
          answers one by one beside 99 streams that wait cost client and server 9,170,888
          instructions (11,947,421 before). The server's part of one answer is 25,047
          alone, 25,461 beside 99 streams and 25,847 beside 9,999.
    - [x] Closed without the change (the lead, 2026-12-31): a time for each stream after
          the stop. A head that goes after the stop prolongs the time of every streamed
          response of its connection, so an end may take the streams then open times
          `write_timeout`; 0294 names that bound. A time for each would need 8 bytes a
          stream, 800 for each connection, 8 MB for 10,000. No client can bring the long
          end about: it needs handlers that hear their stop and then begin their answers
          one after the other.
    - [x] A handler that returns at a read which the stop ended has its response given up
          over HTTP/2 and HTTP/3, by 503 or a reset, whatever it wrote before: a part of
          an echo ended as a whole 200. What it says after the failed read stands, and so
          does `finish()` (`http2_flushed_test`, `http3_server_cut_test`).
    - [x] HTTP/3's awaited `flush()`, and a write with `io::flush`, say true when the
          packets with the bytes are with the socket, as over HTTP/1.1 and HTTP/2, so a
          handler may compute for long behind them (`http3_flushed_test`, and over a
          `net::machine` `web_server_units_test`): step 8 of 0293, first part, by
          [these rows](phase-16-http2-levels.md#step-8-first-part-http3s-awaited-flush).
    - [ ] The rest of step 8: each datagram of HTTP/3 is a send of its own. What was
          counted, and five steps, of which two are built: [QUIC's batches and
          levels](phase-16-quic-batches.md).
      - [x] Its step 1: several sends on the way at once, for io_uring: 32 answers of one
            moment take 38 `io_uring_enter` and not 68, 1 MiB 142 to 172 and not 1,026 to
            1,042 (`quic_together_test`).
      - [x] Its step 2: rounds for HTTP/3, as HTTP/2 has them: ten busy streams' small
            pieces take 10 datagrams and not 20 or 21, 1 MiB 903 and not up to 989
            (`http3_rounds_test`, `quic_shared_packets_test`).
      - [ ] The client's side, `driver::run`, still awaits each send before it makes the
            next datagram: an upload has an `io_uring_enter` for each.
      - [ ] Its step 3: the card told once a turn, with step 6 of 0293, for TCP and UDP
            together.
      - [ ] Its step 4: equal datagrams in one send (`UDP_SEGMENT` on Linux,
            `UDP_SEND_MSG_SIZE` on Windows), after a measurement: instructions for a byte
            of a program that sends pairs both ways. Expected (Claude's, not measured): a
            gain on Windows, where each `WSASendTo` is a call, 989 to 483 for 1 MiB; none
            to speak of on Linux behind step 1.
      - [x] Its step 5: datagrams of 1,444 bytes where the path takes them (RFC 8899's
            probe), on Linux and Windows, and by default with web-server's `web::h3`
            (`quic_larger_datagrams_test`, `web_server_h3_test`).
        - [ ] An image sends none yet: netstack's UDP sockets need `never_fragment()`
              (DF, refused by the link's own size alone), and net-config passes it on.
        - [ ] web-host's own `web::h3`, which hello-web has, does not ask for them.
        - [ ] `hello_web` has 407 bytes of code for larger datagrams and doesn't ask for
              them, against pay-for-use. When the two items above are done: count it
              again, and if an image with HTTP/3 remains that can't ask, decide again
              ([the page](phase-16-quic-batches.md), "What a program pays").
        - [x] A long answer that waits for room in its send ring goes in full datagrams
              where acknowledgments come one by one, not in 1,444 and 956 by turns: 221
              for 300,000 bytes and not 263 (`quic_shared_packets_test`; [the
              page](phase-16-quic-batches.md), "Part-filled datagrams").
        - [ ] What Windows puts on the wire with the option was not looked at, nor a
              client behind a path of less than 1,444 counted (a second size).
        - [ ] A connected client socket with `never_fragment()` and a forged ICMP "too
              big": the kernel may then tell a receive or the next send of it, and what
              the driver does with that was not tried. Nobody connects such a socket
              today: the driver's are bound and not connected.
        - [x] A probe that the socket refuses holds up no flush (`http3_flushed_test`),
              and both sides go on over a real link of 1,400 (`quic_small_link_test`).
        - [ ] Seed 140 of `http3_unread_body_test`'s lossy case (it runs 40): the
              handshake never completes, in each of its settings. Nobody looked why.
      - [x] 45 datagrams of each MiB sent again in the image were the counting program's
            fault: its client's socket held 8 waiting datagrams and dropped the others.
            With `hold_datagrams` at both ends nothing is lost.
    - [ ] Step 6, the card's batch: the Intel cards and the GEM are told of every frame
          (48 register writes for 16 answers of three frames in QEMU, 1.1 in a trial);
          virtio and NetVSC ask the host, which seldom wants to hear. What was counted,
          and a design in four steps, for TCP and UDP: [the card's
          batch](phase-16-card-batches.md).
      - [x] Its step 2: UDP hears `no_buffer_space` for a datagram that the card refused,
            and QUIC asks for room before it makes one (`netstack_full_card_test`,
            `http3_flushed_test`, `web_server_machine_h3_test`).
      - [ ] `room_to_send()` has no destination, so QUIC to the machine's own address waits
            too while the card is full, though its frames never reach the card.
      - [ ] What waited for a neighbor's address goes out when it comes, and a frame that
            the card refuses then is lost without a word: `flush_pending` and
            `v6_flush_pending` drop the outcome. The sender has heard "sent" long before.
    - [ ] An HTTP/3 handler's last word of more than `write_window` (32 KiB) after the
          server's stop is cut: a write that waits for room fails at the stop, which
          HTTP/2's no longer does.
    - [x] The first half of `post_place::may_post()` (`stream->line == this`,
          `detail/server_posts.hpp`) has its case: a second writer comes after the loop
          has taken the first one's piece and before that writer's turn. Without the guard
          the first one then waits for the newcomer's piece too, which a shut window holds
          (`http2_last_words_test`, over eight distances between the two).
  - [ ] `http`'s pipelining client (`pipeline.hpp`) still sends each batch with
        `io::flush`, a system call for each connection on io_uring: its `flush()` and its
        batches share one send. No program in the tree uses it but a benchmark and tests.
        A DNS question over TCP goes with `io::flush` too, one for each lookup that needs
        TCP. So do HTTP/3's answers (`http3/src/response.cpp`), where QUIC does the same
        for `io::write` today. `io::write` serves each of them.
  - [x] An event of an events route and its head go with `io::write`: one event to 100
        listeners on io_uring is 4 system calls over HTTP/1.1, not 102; over HTTPS 1 and
        not 100; over HTTP/2 4 and not 104 on 100 connections, 3 and not 5 on one
        (`web_events_linux_test`; HTTPS counted by hand with curl). Alone it leaves in the
        same moment as before (`web_server_units_test`).
  - [x] Step 4a: a finished pipelined answer over HTTP/1.1 goes as soon as the next
        request's handler waits, and before a streamed one's begins. It waited as long as
        that handler, for good when that one waited for the client's reaction
        (`http_held_test`; `web_server_units_test`, "a ready answer doesn't wait"). When
        there is no memory for the frame of that send, the handler is asked to stop, and
        the answer leaves when it ends, with a 503 in the place of the handler's.
        `hello_web` on KVM, with two kinds of server, grew by 8,752 bytes of code: 3,011
        in `respond_awaited`, 1,762 for `wait_for`, 1,686 for a send with a frame of its
        own, 1,464 in `stream_request`. A server of buffered handlers alone has none of
        these.
    - [ ] Over native TCP a pipelined request still gets 503 when the answer before it has
          the response pool's last buffer: the buffer comes back with the client's
          acknowledgment (`write_owned`), and the next request asks for one at once. By
          reading. A copying write for that one answer would mend it, in a second kind of
          send for every server; or the next request waits for a buffer, which decision
          0124 rules out. To be tried on a `net::machine` with a pool of one.
    - [ ] A pulling handler whose whole body is here already still counts as waiting: its
          first `read()` ends the peer watch, which suspends, so the answer before it goes
          in a send of its own. No watch while such a body is unread would mend it, but
          then a handler that awaits something before it reads doesn't hear that its
          client has gone. By reading; to be counted with the plaintext rows.
    - [ ] Each pipelined request behind a held answer takes one frame more, also when its
          handler never waits, unless the handler returns a `vtr::task` or its awaiter
          says that it is ready (`await_ready`). A route that reads a body always counts
          as waiting. To be looked at with the plaintext rows.
    - [ ] Win back the 8,752 bytes that this step added to `hello_web` on KVM (10,240 in
          `.text` on `qemu-aarch64`, its symbols 8,340). The image has two kinds of server,
          TCP and TLS, and each has its own copy of every row; bytes for both together,
          `footprint.py diff --symbols hello_web -p kvm-x86_64,qemu-aarch64` at ea6be9bd2
          against 2c91e1a00:

          | Symbol | KVM | aarch64 |
          |---|---|---|
          | `respond_awaited`, resume | 3,011 | 2,400 |
          | `wait_for`, all three parts | 1,762 | 1,976 |
          | `send` with a frame of its own (destroy), `send_held` | 1,686 | 1,604 |
          | `stream_request`, resume | 1,464 | 1,512 |
          | `try_hold` | 364 | 384 |

          Won back on 2027-01-01: 816 of `.text` on KVM and 788 of symbols on aarch64 (its
          `.text` has the same size), by `wait_for` as a free function that both kinds
          share, with the other changes of rooms over HTTP/1.1 in the numbers. Places to
          look, none tried: the router's awaiters could give out their task, and need no
          `wait_for`; the awaited and the streamed path could share one place that sends
          what is held. `send` itself depends on the stream and the timers. 316 bytes of
          each `stream_request` are the release of a coroutine frame, written out in
          place.
  - [ ] A TCP retransmission that never left, for want of a buffer or of room at the card,
        counts as one of the twelve tries after which the connection ends (`retries_`).
  - [ ] With jumbo frames (8,960 bytes) a send ring of 16 KiB has no room for four full
        segments (`holding_segments`), so nothing is held: `more` goes at once there.
  - [ ] A tail loss probe can go microseconds after its segment. With several short
        segments out it waits two smoothed round trips and no longer: 0.08 ms after the
        third segment of a stream that writes 494 bytes every 10 ms, while the client
        delays its acknowledgment for 40 ms (`web_server_units_test`, two probes in 21
        segments). It is no fault: RFC 8985 7.2 has that formula as a SHOULD, and permits
        a longer wait only with one segment out. Linux adds `TCP_TIMEOUT_MIN_US` when more
        than one is out (`tcp_schedule_loss_probe`, 6.18; its value was not read).
        To find out: whether a floor of 1 to 2 ms is a deviation; how many probes the
        suite's normal load sends for nothing (`tlp_probes` counts them for a connection);
        and whether that is worth more than the delay of a real loss's repair.
  - [ ] Steps 4 to 10.
- [ ] Who writes a response gets a room, awaited, and writes slices of it in any order
      (the owner, 2026-12-31, on System.IO.Pipelines and after): decision 0294, proposed,
      its step 1 built. It waits for no other item here.
  - [ ] Step 1, small, so that a person can use it: HTTP/2 alone, rooms and the list, with
        today's `write_data` copying the slices. Built, with its users
        (`libraries/net/http2/examples/rooms.hpp`): the owner's sketch, lines from one
        room, a file whose parts are read at once. `io::send_ring` is in the stream
        contract's own files. Left:
    - [x] A fresh reader took the code (2026-12-31): nine findings, all repaired, each
          with a test (`http2_rooms_ends_test`, `http_room_test`), and a random test of
          the whole server (`http2_rooms_random_test`).
    - [x] The same reader looked at the repairs: the nine hold. Three more, repaired with
          their tests: a `failure_response` of several buffers lost its last one, a 204
          said after a slice sent DATA, and text that went with a slice kept its buffer.
    - [ ] Text without rooms had two of the same faults, older than rooms. Both are
          repaired in HTTP/2, each with its test (`http2_held_test`): a graceful stop cut
          a finished answer whose last piece waited behind another (1,000 of 80,000 bytes
          arrived with a window of 1,000), and a text handler without an end kept the
          core at a HEAD. Left: the second in HTTP/1.1 and HTTP/3, read in their code and
          not run; and whether HTTP/3 has the first.
    - [ ] A handler that writes nothing at a HEAD and declares nothing is given
          `content-length: 0` in all three versions, whatever its GET has. It can declare
          the length; RFC 9110 8.6 would rather have none.
    - [ ] Over `web-server` too: it takes no streaming handler of a program's own, so the
          examples run on `http2` itself. With step 3.
    - [x] New mutation entries for the rooms and for the signature's checks, after the
          reader's findings.
  - [x] Step 2, HTTP/1.1: while the handler runs, the connection alone writes to the
        stream. A small answer keeps its Content-Length and its one send. The cases for a
        response's ends are a suite that both versions run
        (`vtr/http/testing/room_ends.hpp`). The design and its ends: "Rooms over HTTP/1.1"
        below. Two fresh readings of the code, ten findings, all repaired, each with a
        test that was red before.
    - [ ] Two numbers that need a quiet computer: from which size a slice is better sent
          from where it lies than copied behind the head (1,024 bytes now,
          `copied_below`), on io_uring and the native stack; and 4 MiB in rooms against
          `write(lease)` over native TCP, which has one copy less.
    - [ ] An answer that was held goes lost with a refused frame, over TLS alone, when it
          was given to the write that was refused: the connection ends without either
          answer. The lease has to stay with the connection until the write exists.
    - [ ] Text over HTTP/1.1, older than rooms: a handler that writes and then flushes
          (or fills a buffer) before its end, and a refused frame of that first send (two
          on GCC): the connection ends without an answer, where rooms give a 503. Seen on
          2026-12-31 with `each_refused` (now in `rooms_twin.hpp`) and a handler
          `write("sm"); flush(); write("all")`. Behind the head such a frame cuts the
          answer. Rooms await the stream's writes in the loop itself; the same in
          `response_stream`'s sends changes the frames and the bytes of every program.
    - [x] Repaired: a text handler that sent its head and then read the body of a client
          that waits for `100 Continue` sent that line in the middle of its answer
          (`http_expect_test`). By reading: HTTP/3 answers 100 at the request's head and
          hasn't the fault, and HTTP/2's server sends no 100 at all.
    - [ ] A client that waits for `100 Continue` over HTTP/2 waits until its own patience
          ends (curl's is a second). Read in the code, not run.
    - [x] Repaired: on a stream without `write_gather` (TLS), `io::write_all_gather` gave
          each range but the last with `io::write`, so a chunk was three records. It is
          one (`tls_stream_levels_test`, "a table of pieces").
  - [ ] Step 3, HTTP/3. From here one handler works the same over all three.
  - [ ] Step 4, the packet's numbers (`next_packets()` too, which 0293's step 4 does not
        build, and `fill()`), counting what all
        streams of a connection have waiting, with a stream of small rows as their user.
- [ ] Fewer copies below a response: [phase-16-copies.md](phase-16-copies.md), after
      0293's step 3. A baseline of cycles for one answer sets the marks; then TCP's send
      ring on demand, TLS takes pieces, HTTP/2 hands long slices on (after 0294's step 1),
      the record in TCP's ring (after its hit rate is known), HTTP/3.

### Step 3: which bytes are held, and who lets them go

What step 3 builds. A fresh reader checked it before any code, and its findings and the
lead's decisions are in it. Where a line says "today", it was read in the code at
1ffce4779.

**The states.** Three places hold bytes that could leave:

| | Where | Which bytes | Who owes the release |
|---|---|---|---|
| P | TCP's send ring | the tail shorter than a full segment that was given with `more` since the last write without it | the caller of the TCP stream |
| T | TCP's send ring | the short tail of a `write`, until the turn ends | the stack: the end of `poll()` |
| S | TLS's `plain` | what was given with `more` since the last write without it, while less than `plain` holds | the caller of the TLS stream |

Beside them stands one debt, D: TLS gave a record to TCP with `more`, and has not yet
written below without it.

**How they are kept.**

- `tcp::connection` has one count, `promised_` (4 bytes): how many bytes at the end of the
  ring may wait. `write(bytes, more)` adds to it, saturating, or sets it to 0; `release()`
  sets it to 0. A count and not a sequence number, since a mark left behind would mean the
  opposite after 2 GiB.
- **One question, `held()`,** says whether what is unsent stays: it is less than a full
  segment, it is at most `promised_`, and the ring has room for four full segments. (A
  writer that finds such a ring full has four segments' bytes there. Either more than
  three are on their way, and an acknowledgment will come; or at least one is unsent,
  which isn't `held()`, so the ordinary rules for windows, probes and timers apply. What
  is on its way can be many short segments, or some shortened by SACK blocks, so the
  acknowledgment may be a delayed one, up to 40 ms, as before. In a smaller ring that
  would be the ordinary case, so nothing is held there.) It is asked for new data that
  would empty the ring, before Nagle's rule, so that it arms no persist timer; never for a
  retransmission, a probe or behind a queued FIN. Full segments always go: an output of
  several is cut at the last full one.
- `idle()` counts a held tail as nothing: nothing is in flight, and the rest is `held()`.
  So the keep-alive goes on, and a persist timer that runs is stopped. Without that, the
  timer counts probes that never leave and resets a live connection. Being promised isn't
  enough for it: with a closed window and full segments behind it, the probes go on, or a
  lost window update would stop the connection for good.
- **A writer that waits says nothing about it.** An owned write can wait though the ring
  is not full, for `lend_room()`: that doesn't count a held tail, which waits for that
  write.
- `write_now` runs the output only when a full segment or something else is due. A `more`
  or a short `write` that would send nothing takes no frame, and blocks nobody when there
  is none.
- T is P plus a place in a list. For a `write` the stack gives the bytes to the connection
  as promised, and puts the slot in the list. The list's pass calls `release()` and sends.
  So the connection knows one state, and not two. A `more` after a `write` in the same turn
  is let go with it: allowed, and the count of segments is the same.
- The list uses the links of `blocked`. A slot is in neither, in `turn` or in `blocked`:
  one that is blocked needs no turn, since its retry sends all, and a retry releases
  first, a promise with it. The transitions:

  | From | To | When |
  |---|---|---|
  | neither | `turn` | a short `write` was taken; a `write` or `flush` that was taken in part counts as one |
  | `blocked` | `blocked` | the same: a write enters `turn` only when the slot isn't blocked |
  | `turn` | `blocked` | any output finds no frame or a refusing card (an acknowledgment, a timer, a read's window update): out of `turn` first |
  | `turn` | neither | the pass unlinks the slot before it sends. `flush`, an end, `shutdown_write()` and `close()` send at once and leave the slot in the list: the pass then finds nothing to send |
  | either | neither | the slot is released, by an abort inside the pass too: from the list that it is in |

- The pass calls `after_change` as the retry does. That can release the slot, or write for
  a waiting writer and enter the slot again. Nothing resumes inline there, so no handler
  runs in the middle of a pass, and a pass is not entered from itself.
- The pass runs at the start of `poll()`, at its end, and after every 64 resumptions
  inside it. At the start for what was written outside `poll()`, which would else wait for
  all timers that are due. One batch of wakeups has no bound today: 33 to 39 ms for 10,000
  connections ("`stack::poll()` in turns of a millisecond"), and the first answer would
  wait that long. It takes as many slots as the list had when it began, for a frame to our
  own address can bring in a new one.
- While the list has a slot, `next_deadline()` is "now". That is asked of the list itself:
  a lowered `next_deadline_` would be lost when `recompute_deadline()` runs.
- TLS has the same count over `plain`, and a bit for D. The pump starts when `plain` has
  more than the promised bytes, or is full, or a flush or an end is wanted, or `out` has
  something.
- **The level below comes from the bytes that are sealed,** decided before they are:
  `flush` if a flush covers the last of them, else `write` if any of them is not promised,
  else `more`; and `more` while the pump will itself write again at once. A `more` that
  came after a `write` can't take the written bytes back. The level stays with the record
  until the transport has all of it.
- **Before the pump stops,** and when a write ends without starting it: if a flush is
  owed, or D stands and nothing is promised, it makes one empty write below with that
  level.

**What happens to them.** A row is an event; "goes" means to the card, as far as the windows
and the card allow.

| Event | P (TCP, `more`) | T (TCP, a turn's `write`) | S (TLS, `more`), and D |
|---|---|---|---|
| more `more` | stays; each full segment goes at once | stays in the turn; goes with the new bytes | stays; `plain` full: a record, passed with `more` (D begins) |
| `write` | becomes T with it | joined, one segment at the turn's end | sealed with it at once, passed with `write`; D ends |
| `write` of 0 bytes | becomes T | stays T | sealed. With nothing in `plain` and D: an empty `write` below |
| `flush` | goes inline, before the call returns | the same | sealed, passed with `flush`. **Also with nothing held:** an empty `flush` below, else it lies about T; also when a pump runs and `plain` is empty: the pump makes it before it stops. Today neither happens |
| `end` beside a level | goes inline with the FIN, also with `more`: nothing can join it any more | the same | sealed with close_notify; passed as `write` with `end`, for an end forces nothing. No transport here makes a difference |
| `shutdown_write()` | as `end` | as `end` | as `end` |
| `close()`, destruction | goes inline, the FIN behind it. With unread input, also behind a gap: goes inline, a reset behind it. That drops what is unsent, and this can say why the connection ends (a 503, an alert) | the same; before this step it was on the wire by then | S is dropped, as today: `close()` is a truncation. D goes with the transport's `close()`. The contract promises neither: `io::end` and `shutdown_write()` let go of a promise, `close()` doesn't |
| `abort()` | dropped, reset | dropped; out of the list when released | dropped; no alert |
| Reset by the peer, time-out, address lost | dropped; the next operation says so. Nobody is woken for the promise alone | dropped; out of the list. A pass that meets it sends nothing | S stays until the next write or read finds the failure, then is dropped |
| Peer's window closed or smaller than the tail | stays; full segments wait for the window as today, and are probed for. A held tail alone starts no window probe, and a persist timer that runs is stopped | at the turn's end the persist timer takes over, as today | a record waits in TCP; `plain` fills behind it |
| Peer's largest window under one segment | a full segment or more is unsent: what fits goes by the rule for silly windows, also when all of it is promised. A short tail that fits whole: held | goes | - |
| A writer waits, for whatever reason (a full ring, an owned write without room) | stays: the ring has four segments' bytes, of which more than three are on their way or one is unsent, and that one goes by the ordinary rules | the same | `plain` full always seals, so a write waits for the pump alone, never for a promise |
| Ring smaller than four full segments | never held: goes at once | goes at once | - |
| No frame, or the card's ring is full | nothing of it is due. When something else blocks the slot, it goes with the retry | goes to `blocked`, and leaves with the retry | - |
| No memory for the pump's frame | - | - | both directions end (`lose_output`), as today: D is then TCP's `close()` to redeem |
| Record can't be made (`conn_->write` refuses) | - | - | output ends with `connection_aborted`, as today; S is dropped |
| Retransmission, tail loss probe | a retransmission ends at SND.MAX, so it takes none: the peer's acknowledgment would else be past what we count as sent, and be dropped. A tail loss probe, and what goes again after a timeout, are sent as new data and may take held bytes | the same | - |
| Segment size falls or grows | asked again at the next output: a tail may now be a full segment, and goes | the same | - |
| Write canceled before it took a byte | the promise before it stands; its caller still owes | T stands and goes | the same |
| Write canceled, or completed short, after some bytes | of a `more`: stays P. Of a `more` with an end: T, for the end was to let it go | of a `write` or a `flush`: T, goes at the turn's end, for the caller needn't come back | with a pump running, the cancellation ends the output, as today. Without: as the level said; with nothing in `plain` and D, an empty `write` below |
| Owned write (a lent lease) over one segment | the tail keeps the caller's lease in the ring until it is acknowledged | for one turn | - |
| Keep-alive | held bytes alone count as idle, so its probes go on. Today unsent bytes stop them | no difference | - |
| KeyUpdate, alert, an answer to a peer's record | - | - | leaves alone, passed with `write`; S stays, and is sealed under the new key. D ends |
| An acknowledgment is owed | goes alone at once; the connection doesn't tell P from T | the same, so that duplicates keep their number. A delayed one rides with the turn's end | - |
| Never redeemed | held until `close()`; no timer. `send_marks()` has `sent < written`. A dead peer is found by keep-alive alone, where it is on | can't happen | held; `held_plaintext()` tells it. The peer waits for good |
| The stack is destroyed, or its loop stops, before the turn's end | lost, as all that is unsent | **lost; today it was with the card.** In `exec::run` the stack is still polled after a task that ends in the ready queue or in the stack's own `poll()`; not after one that ends in a source polled behind the stack, nor after one that never suspends, for `done()` is asked first: its T waits for the next `run()` on that stack. `close()` sends inline, so it takes a stream left open | - |

**What is later than today.** Three things, all within one pass:

1. A program that writes and then computes for 5 ms without an await: its bytes leave after
   that, and today before it. That is what `flush` is for; the guides of `netstack` and
   `net-config` get the sentence.
2. In a pass that resumes many, an answer waits for the rest of its 64. The bound counts
   resumptions and not time: a first TLS flight can wait for up to 63 other signatures. A
   write made outside `poll()` waits for the rest of the executor's own 64.
3. `send_marks().sent` moves at the turn's end. hello-web's page of deliveries reads it.

A lone write in a turn with nothing else ready leaves in the same `poll()`, before the loop
sleeps, and at the same time on the virtual clock.

**What it costs a program that names no level.** In `poll()` and `next_deadline()` a test of
the list: images with UDP alone pay these bytes too, against 0293's item 19 ("+0 without
TCP"). An empty hook keeps it to a few; the first build says how many. A connection: 4 bytes
and a flag, no new links. A TLS stream: 8 bytes and a bit.

**Nagle** goes off by default in `tcp` (0293's item 9). `rfc9293.md` changes with it:
SHLD-7 (no longer the default), MAY-15 (a send can now say it), MUST-60 (bytes are held
only on request).

**Decided after the reading.**

1. The rule of two unacknowledged segments was to stay, asked when a writer begins to
   wait. Built, its lines made no difference that a test could find: a ring of four full
   segments that is full never waits for its promise ("How they are kept"). So the ring's
   size is asked instead, and nobody asks the writer. Its cost: a ring of 16 KiB holds
   nothing for segments of 8,960 bytes.
2. `close()` neither seals nor promises. `more` is the caller's promise, so a `close()`
   without an end is a broken one: TCP still sends what it has, TLS drops it. Sealing
   there would help on our TCP alone, and make a reset of an orderly close on RIO.
3. Two faults of today that holding makes ordinary are repaired before it, each by itself:
   a window probe counts as unanswered though it never left, and a retransmission takes
   unsent bytes with it.

**What the simulator can't show:** latency that comes from computing (count the order of
frames instead), the time of real handshakes, and an empty flush or a close on io_uring,
IOCP and RIO, which steps 4 and 5 test on their own systems.

**Who sees that an answer has left.** The event log ends a request when its answer's last
byte is with the card, and says when the client has acknowledged it. It asked all
connections with an answer on its way, for each frame sent and each one received. Since an
answer waits for the turn's end, all answers of a turn are on their way together, so that
work grew with their square. Now each connection waits for itself:
`co_await stream.changed()` returns after the stack sent something of that connection,
heard from its peer, or ended it.

| Event | What the waiting coroutine sees |
|---|---|
| A turn's end, a retry or a timer sends its bytes; the peer acknowledges; the connection ends | wakes at the next poll, at the same time on the stack's clock |
| Its own program writes with `flush`, or a full segment, and nothing waits any more | nothing is told: who wrote looks at `send_marks()` |
| Nobody waits | no test and no field: the place is the one in which a connect waits, which an open connection has no use for |
| A second coroutine waits on the same connection | a panic, as with a second writer |
| The stream is moved | nothing: the wait holds the connection's number, not the stream |
| The stream is closed or aborted, by whomever | wakes with `false`; asked again, `false` at once |
| The coroutine is destroyed while it waits, or when it is woken already | it leaves the place, or the list of the woken |
| The slot gets a new connection | nothing: a slot is given back only after its waiter was woken, and the number has a generation |
| Two changes before it runs | one wake-up; it reads the marks then |
| It is canceled | wakes with `false` |

The log's side: a connection with an answer on its way has one small coroutine that waits.

| State of an answer | Said in the log | Looked at |
|---|---|---|
| Its handler still runs (an event stream) | nothing; there is no record of it here yet | never |
| Its handler has ended, and not all of it is written (HTTP/2's window keeps it back) | nothing; its end when it is written, or when the server ends the connection | never |
| Reset by its client, or its connection ends | its end, in the turn in which the server reads that. A live-log stream over HTTP/2, on a link of 40 ms each way: 80 ms after its request, which is when the reset of its first DATA arrives; and at once when the client ends the connection (`hello_web_events_h2_twin`) | never |
| Written, and all with the card | its end | at once |
| Written, waits for the turn's end or the next answer alone (`marks::held`) | nothing | when its connection changes |
| Written, waits for a window, a card or its TLS stream | "sending", once | when its connection changes, or its TLS stream seals or writes |
| Sent, not acknowledged | nothing more | when its connection changes |
| Acknowledged | "acked at" | then over |
| Its connection closes | its end, and no "acked at" | then over |
| No memory for its record or for the coroutine | its end, when the handler answers | never |

### Rooms over HTTP/1.1 (0294, step 2)

Built, in `detail/server_rooms.hpp` and `detail/server_rooms_send.hpp` of `http`. This is
the design that it follows: "today" is main at 0ca134f52, before it. The names of tests
are a part of a case's name in `http_rooms_test.cpp`, `http_rooms_short_test.cpp` and the
suite of ends.

**The choice that the rest follows from: the connection itself is the pass.** 0294 has a
second task that writes while the handler runs. Here the handler gets the task, and the
connection's own coroutine sends, as HTTP/2's loop does:

1. The connection starts the handler and has control again when the handler first
   suspends, or has ended.
2. It sends what is written, a buffer's worth at a time. A held answer to an earlier
   request goes in front of the first send, and alone when nothing is written yet.
3. With nothing left to send it waits for a write, a flush, or the handler's end.

| | A second task that sends (0294 as written) | **The connection sends** |
|---|---|---|
| Two writers on the stream | each other write has to queue at a door | can't happen: the handler never writes to the stream |
| A small answer | posts a wake that finds nothing, so it needs a frame and a timer for it | **no wake:** the handler has ended when the connection has control again |
| A held answer to an earlier request | waits for the first slice | goes when the handler suspends |
| Price | a frame and the door | the handler's task is not a part of the connection's frame under Clang, and one small frame around it tells of its end. For handlers with rooms alone |

This answers 0294's open question what the first slice's wake costs: there is none. A
write posts one only when the connection waits, that is after the handler has suspended.
`http` needs no executor for it: the connection waits in a timer's sleep, and the wake
cancels that, as `http2` does (`server_tasks.hpp:72`).

**1. The owner's sketch, unchanged.**

- **The order of the writes is the order of the body, in every version** (0294, D2). A
  slice's place in the buffer says nothing about its place in the body. So HTTP/1.1's one
  order is the one that HTTP/2 has within a stream, and the sketch's first write, later in
  the buffer, goes out first.
- **Nothing waits for a slice that isn't written.** The server doesn't know that there
  will be one.
- **What a flush answers.** `write(slice, io::flush)` doesn't wait: true says that the
  slice has its place, and that it and all written before it go as soon as the handler
  suspends or ends. `co_await out.flush()` is true when the stream below has taken, with
  `io::flush`, all that was written before the call, and false when it couldn't. It speaks
  of no other bytes, so it can't lie about a slice that is still being filled. What others
  write after the call isn't waited for: each flush notes the count of bytes written at
  its call.
- **A handler that computes for long after `write(slice, io::flush)`** keeps the core, and
  the slice waits for it. `co_await out.flush()` before the computing sends it, and the
  guide says so: that one sends now. HTTP/2 is the same, and stays so (0293, item 3 and
  step 7, closed without the change). To send inside every `write` would run the sender
  inside the handler, and would cost the sketch its Content-Length and its one send.
- **The guide, for someone whose first slice comes last:** "The client reads your slices
  in the order in which you write them. If what comes first is ready last, keep the others
  in your hand and write them behind it; the example of a file does this in a few lines
  (`in_order`). Nothing can be sent before the first part is there, over any version. Fill
  in any order, write in the reader's order." With it the case that needs no sorting: a
  length or a sum in front of its data is `buf.slice(0, 4)`, filled last, written first.

**`more`** says what it says over HTTP/2 when this is built. By 0293's items 12 and 13
that is: it goes when the connection has nothing else to do, so at the handler's next
suspension. This connection has control there anyway, so for handlers with rooms item 13
is done here, and step 7 is left with text. Its price, as there: an answer that awaits a
database between two slices has gone in part, so it is chunked, and a throw after that is
a cut connection and not a 500. The case is in the shared suite, so the versions can't
differ. (Today's HTTP/2 case, "one written with more waits", changes with 0293's step 4.)

**Who sends, in each state.** One coroutine runs at a time, and between the look at the
list and the wait there is no suspension, so no wake is lost.

| Event | First run (the connection is below the handler on the stack) | Connection waits | Connection sends | Handler has ended |
|---|---|---|---|---|
| A write, a flush | into the list, nothing posted | posts the wake, once | into the list; looked at after the send | false |
| First suspension, nothing written, an earlier answer held | the held answer goes alone, with `io::write` | | | |
| `send_room`, four on their way | suspends, so the connection sends | can't be: it would send | in line | empty |
| Handler ends | the small answer, below | posts the wake | looked at after the send | |
| Handler throws | 500, or `failure_response` | the same if no head has gone, else the connection is cut | the send ends first, then as left | |
| `abort()` | list dropped, connection cut | the same | the send ends first | |
| A send fails, throws, or has no memory | the one failure path, below | the same | the same | connection ends |
| The server's stop | the handler has `out.stop()` | what is left has one `write_timeout`, below | the same; the send under way goes on | the same |
| The connection's frame is destroyed | can't be | the handler's frame first, then the list | the sender's frame first, then the handler's, then the list; the slices under the send stay, below | the list |

- **A send has at most a buffer's worth,** the front (head, size line, table) and the
  short slices copied behind it included. So a client gets `write_timeout` for each
  buffer, as with text and as HTTP/2's suite asks, and not once for four of them.
- **The level of a send,** the first that holds:
  1. `io::flush` when it reaches the count of a flush that was asked, by a slice's level
     or by an awaited `flush()`, whatever follows it in the list. With `more` the layer
     below may keep the tail, and if the next send then fails, a flush has said true about
     bytes that never went.
  2. `io::more` when the rest of the list follows.
  3. `io::write`.
- **A flush behind bytes that went already** with `io::write` or `io::more` sends an empty
  `io::flush`, and is true when that one has ended. Nothing else gives the promise, since
  the stream was never asked to let go. Only when the last send was an `io::flush` itself,
  and reached the same count, is there nothing to do.
- For this `room_list::due_` becomes the level that was asked (`more`: not due), one state
  instead of a second flag; HTTP/2 asks the same question.
- **What the loop asks is "was anything written since the last send",** not "is the list
  empty". For a HEAD, a 204 or a 304 a slice is passed over and leaves no piece, but it
  was written, so the head goes at the next suspension as a GET's does. Without this an
  events page never answers HEAD.
- **The stop** has HTTP/2's rule, with the same time: "The stop, one rule" below. Text has
  it too: the stop cuts no send (the repairs below, `send_limit`).
- **A send whose frame is destroyed** must not free the slices that the system still
  reads. A gather's lease holds only its table, so here that lease has a release function
  that lets go of the slices in it, as `phase-16-copies.md` has it for HTTP/2. The front's
  buffer and a held answer that goes with it are let go in the same function.

**One failure path, for every kind of handler.** A send can fail as a value, the stream
can throw, and the pool can refuse the front's buffer or a frame (the sender's, the
gather's, the one for `100 Continue`). Meanwhile the handler may run on, and may be
reading its body or hold a borrowed piece of `in`. So:

1. The failure is caught where the send is awaited. Nothing leaves `stream_request` while
   the handler's task exists: some streams panic when an operation is destroyed in its
   middle.
2. The list is closed: writes and flushes say false, rooms are empty.
3. The handler's own stop is requested. It is a source linked to the server's stop, which
   today only a handler of both kinds has.
4. Its end is awaited, and the peer watch paused.
5. Then, and not before, `in` is free: 503 from it when no head has gone and the client is
   still there, else the connection is cut.

A text handler calls the stream itself, so a failed send is its own `false` today, and a
refused frame is an `out_of_space` in the handler. There the path is steps 4 and 5, which
it has. What it costs a program without rooms is counted with build 3; over some hundred
bytes it is a question to the lead first.

**What a cut is.** A reset drops what the stream has taken and not yet sent: the bytes of
which a flush said true, what is there of a body that fell short, and earlier pipelined
answers. So:

| The framing of the answer | Cut by |
|---|---|
| Chunks without the last one, or fewer bytes than the length says | an orderly close: the client sees by itself that it is not whole |
| HTTP/1.0 without a length, where the close is the end of the body | a reset |

Text that throws after its head resets today in every case. With rooms the table holds;
for text it stays until a user asks, since a client may rest on the reset.

**Who waits.**

| Who | For whom, and what ends it | How long | Next in line | No memory |
|---|---|---|---|---|
| `send_room` | a buffer sent; the list's end. Not the stop | bounded by the sends in front, each `write_timeout` | one is called for each buffer | the wait's frame: the response fails, 503 or cut |
| `flush()` | the send that takes its last byte; the list's end | the same | any number, each at its own count | the same |
| `finish()` called by the handler | the last send; the list's end | the same | one only | the same |
| `body.read()` that owes `100 Continue` | that send; the list's end | one `write_timeout` | one reader | as today |
| The connection, idle | a write, a flush, the handler's end; each posts | as long as the handler takes; after the stop until the noted end, when the list ends | | its sleep needs none |
| The connection, a send | the stream | `write_timeout` | | the one failure path, above |
| A server's end | the handler, and the sends that are left | one `write_timeout` after the stop, or after the head when that goes later; then the handler's own end. A caller with a shorter time ends the stream's writes, as `web-server` does for HTTP/2 | | noting the time needs none |

No other wait has a time of its own beside the send's, so there is one place that says
that a client is too slow. Every wait for the list has a send under way or a connection
that is about to send: a flush, a full list and the handler's end each make it due.

**The stop, one rule.** An earlier form of this design gave what is left the config's
`linger` (1 s). HTTP/2 gives it `write_timeout`, and so does this, for three reasons:

- `linger` is the time in which unread input is drained before a close. It may be 0, and
  then a handler's last word would be lost by a setting that speaks of something else.
- One handler is to behave alike over every version, its last word too.
- The reason for the shorter time was wrong. It said that `web-server` stops a handler
  only when `last_answers` (5 s) is over. That is so for buffered answers; a request that
  streams is told at once (`visit::ends`, `visit::streams`), as over HTTP/2.

| When | What happens |
|---|---|
| The stop | The handler's `out.stop()` says it, and no write, flush, `finish()` or `send_room()` does. The connection notes the time in the token's callback and has itself woken |
| The stop was there before the handler began, or comes inside the call that starts it (`web-server` does that) | the token takes no callback then, so the connection looks at it after the start and notes the time itself |
| A send under way | goes on. Its own `write_timeout` began before the stop, so it ends in time without being armed again |
| Each later send | has `write_timeout`, but ends at the noted time plus one `write_timeout` at the latest |
| The head hasn't gone at the stop | the time begins with the head |
| The time is over, something is left or the handler still writes | the list ends: writes and flushes false, rooms empty. The connection is cut, which the client sees, and the handler's end is awaited. So a writer without an end ends, also one that never looks at its stop |
| The handler only waits, deaf to its stop | as today: it holds the connection's end. The list has ended, so nothing that it says later goes |
| The handler has returned in time and all has gone | the orderly close, with its `linger` for unread input (the repairs below) |
| Requests behind it | aren't begun after the stop, as today |
| `body.read()` after the stop | `canceled`, and the response is left alone (the repairs below); no `100 Continue` is sent for it |
| The stop comes while the rest of the body is drained behind a finished answer | the drain ends, and the answer goes with `Connection: close` |

**What `send_room()` does at the stop:** nothing else than before it. It gives a room, and
waits while four buffers are on their way, so a last word that needs a room has one. It is
empty only when the list has ended: after the time above, or when the client has gone.

**Repairs to what the server does at a stop, before build 3,** for every kind of handler,
in a change of their own. HTTP/2 is the measure. They are built (`http_stop_test`).

| Before | Now |
|---|---|
| A stop that ends `body.read()` is `connection_reset`, and `fail()` gives the response up. What the handler writes then is dropped | The read is `canceled`; what the handler says goes, with `Connection: close` |
| A stop that ends the drain behind a finished answer drops that answer, for a streaming and for a pulling handler | It goes, with `Connection: close` |
| Each text send heard the stop's token, also one that began after the stop. io_uring, IOCP and the simulated byte stream refuse a write whose token was requested before it, so a last word of text was lost there; native TCP and TLS sent it | No send hears the stop. One that is under way keeps its `write_timeout`; the later ones have one together, from the stop, or from the first of them when none was under way. Every stream refuses a write whose token was requested before it, by the contract |
| A close after the stop didn't linger, so with unread input the stack sent a reset, which can drop the last answer | It lingers, `linger` at most, after each request. A connection that waits for one closes at once: it has nothing to lose, and a server with a thousand of them would end a second later for it |
| Over TLS the close dropped what TCP hadn't taken of an answer whose head had promised to keep the connection | After the stop an answer's end is awaited down to TCP, also one that ended just before it (`web_server_last_word_test`); a head that goes after it says `Connection: close` |
| The stop ended a rejected connection's 503 and the reading behind it | Only its own short deadline and `cut` do |

**A handler that got `canceled`** and then neither writes, sets another status nor calls
`finish()` has its response given up: a 503 when no head has gone, else a cut, which over
HTTP/1.0 without a length is a reset. What it wrote before the `canceled` doesn't count,
nor does an added field: neither says that it knows of the cut, and a 200, or the end of
an echo's first part, would say that the upload arrived. HTTP/2 and HTTP/3 get the same
rule in a batch of their own.

- [x] The Linux web host's `cut` reaches HTTP/2 and HTTP/3, and a second Ctrl-C of
      `examples/https` its HTTP/2 (the table "The cut, one word" below): `http2_cut_test`,
      `http3_cut_test`, `hello_web_linux` and `https_h2_interop` with a client that takes
      no body. Over HTTP/3 the Linux host's 5 s are also the drain's, so there no test of
      the host tells the two apart.
- [x] A status that changes after a write loses nothing over HTTP/2
      (`http2_late_status_test`, for text, text beside rooms and slices): written bytes
      are let go at the write for HEAD alone, else when the head is made, and the head
      settles the status. Over HTTP/3 the first write sends the head, so nothing was lost
      there (`http3_late_status_test`). `write("", io::write)` sends the head in both.
- [x] HTTP/3's server after a fresh reader's seven findings: a refused head is answered
      when its handler has returned, which keeps the request until then
      (`http3_refused_head_test`); a flush or write is false once an error threw the bytes
      away, and a flush counts a pending FIN and the QPACK inserts that its head refers to
      (`http3_flush_lost_test`, `http3_flushed_test`); the end is bounded, and no client
      is taken after the stop (`http3_cut_test`, `http3_server_stop_test`). Over HTTP/2
      nothing follows a send that failed inside a frame (`http2_lost_test`).
- [x] A request's body that nobody reads gives the client its stream back over HTTP/3,
      however the request ends and whenever the body arrives (`http3_unread_body_test`,
      `quic_streams_test`): four ways lost one of its eight streams for good. HTTP/2 gave
      stream and window back already (`http2_unread_body_test`).
- [x] The 100 ms of `last_words` bound HTTP/3's end also when its driver waits for a send
      that the socket doesn't complete (`http3_cut_test`, with a socket made for it). By
      the code ours on Linux waits so while its send buffer is full; that wasn't tried.
- [ ] Over HTTP/3 a handler that throws after its first write, before QUIC has sent a
      packet with it, gives a reset without a head; HTTP/1.1 and HTTP/2 answer 500 or 503
      there. QUIC has the head by then and can't give it back. It would need a call that
      takes unsent bytes of a stream back, with QPACK's table as it was. The client sees a
      failure either way. Seen when the frame of `flush()` is refused.
- [ ] A rejected connection's 503 is given to the stream in one `write`
      (`served::reject` in `http`, `reject_plain` in the web host), so a stream that takes
      a part of it cuts it there. Seen on a simulated pipe of 50 bytes, older than these
      repairs. `io::write_all` is the likely repair; it needs its frame, and a place for
      it when memory is short, which is when these answers are sent.
- [ ] A connection whose request's head has come in part lingers at the stop, up to
      `linger` (1 s), though its client has no answer to lose: only one that waits for a
      request's first byte closes at once (`idle_`). A server whose clients are all in
      the middle of a head ends that second later. Read in the code, not timed.
- [x] A reset that cuts an HTTP/1.0 answer without a length waits up to `linger` when a
      whole answer went before it on the connection, which it took along before, for rooms
      and text (`http_late_reset_test`; seed 979952148 of `http_rooms_random_test` over
      TLS found it). The wait is the ordinary close's: it reads and discards, and a
      stranger holds the connection no longer by it. It doesn't ask what the client has
      acknowledged: that is no proof of what its program has read, a client's stack may
      drop it at the reset, and over TLS it says nothing of the record's reader. Native
      TCP could tell (`unsent_or_unacked()`), the stream doesn't pass it on; of Linux
      (`SIOCOUTQ`) and Windows (`SIO_TCP_INFO`) we know only that they can be asked,
      without an event, and neither was tried.
  - [x] Text that throws behind its head over HTTP/1.1, or with a declared length, closes
        in good order, as rooms do: no reset where the framing shows the cut. This narrows
        decision 0096 item 19's "never a graceful close" to answers that only the close
        ends, which is the case that the record gives as its reason.

**The price:** a server on `http` itself can take a `write_timeout` (30 s by default) to
end, when a client reads slowly or nothing. Who wants a shorter end gives
`server_config::cut` a token and requests it some time after the stop: each send listens
to it in the place of the stop, so it costs a connection nothing. `web-server` gives it
its own (`last_answers` after its end began); the Linux hosts of the web applications
request it after 5 s.

**The cut, one word in all three versions.** `server_config::cut` is a token in `http`,
`http2` and `http3`, and says: what a stopped server still sends ends now. It is requested
at the stop or after it. The second token of `http2`'s `run(ending, stop)` and `http3`'s
`serve(ep, ending, stop)` was called `cut` too and is another thing: it is the stop of the
handlers that `ending` left alone, and what they then answer is still sent. It is called
what it is, `stop`.

| At the cut | HTTP/1.1 | HTTP/2 | HTTP/3 |
|---|---|---|---|
| A send is under way | it ends, and the connection | the same, for all streams | the connection is closed (`H3_NO_ERROR`) |
| An answer waits for the client's window | | the connection ends | closed |
| A handler still runs | its next send fails | its stop is requested, its writes fail | the same |
| A request is still arriving | its own limits | the connection ends | closed |
| Only the client's last words are read (`linger`) | ends | ends | the server ends once each CONNECTION_CLOSE has gone, 100 ms later at the latest (`last_words`), without its closing periods: RFC 9000 10.2 has them so that late packets are answered, and lets an endpoint go sooner. What still comes meets a closed port |
| A client comes after the stop | not accepted | the same | refused at once (CONNECTION_REFUSED), and it takes no slot |
| It was requested before the stop | a send ends at once; the rest waits for the stop, which then lets nothing go on | the same | nothing until the stop, which then lets nothing go on |
| A handler listens to no stop | the server waits for it | the same | the same |
| It is never given | no cost but the token | the same | the same |

Who requests it: the Linux host 5 s after its stop, counted from the stop and not from the
return of its servers, for HTTP/3's own drain may take as long before they return; `https`
at a second Ctrl-C; `web-server` when `last_answers` is over, for HTTP/1.1 and HTTP/2. Its
HTTP/3 keeps half a second more: the handlers that are told only then may still answer.

**A flush behind bytes that went below without one,** built with these repairs, for text:
the connection notes whether its last send was `io::flush`. If it wasn't, a flush that
finds nothing buffered makes an empty send with `io::flush`, for TCP keeps the tail of a
plain write to its turn's end. Behind a flush it makes none. Rooms take the same bit
(build 3).

**A waiting stream holds no buffer.** While a handler waits for an event and all that it
wrote has gone, the response holds none of the pool's buffers:

| Buffer | When it goes back |
|---|---|
| A room's | with its last slice's send, when the program keeps neither the room nor a slice |
| The room that text was gathered in | when the connection takes its bytes, which is at the handler's next suspension, also for text written with `more` |
| The front's (head, size line, short slices) | it is taken for a send and given away with it. Over native TCP it lies in the send ring until the client's acknowledgment |
| An earlier request's held answer | it went in front of the first send |
| The layer below | nothing waits there either: the last send of what there is never has `io::more` |

The connection keeps its one receive buffer, as every HTTP/1.1 connection does, an idle
one too. The test: a stream that wrote text, a slice and a flush, and then waits; the
response pool has all its buffers, on the simulated stream at once and on the native stack
after the acknowledgment.

**What a response needs of the pool.** Each send needs one buffer for its front, beside
the rooms. So a response uses up to five (four rooms on their way or in hand, and the
front), and two at least. Without a rule, four rooms of its own in a pool of five, with
another response's buffer out, would cut a healthy response after its head.

- **The rule: a room that would take the pool's last buffer isn't lent while a buffer of
  the same response is on its way.** `send_room` waits in line then, as behind four, and
  is called when that buffer comes back. So in a small pool a response goes more slowly
  and is whole.
- With nothing of its own on its way, the last buffer is lent: waiting would wait for
  others, which decision 0124 forbids. If the front then finds none, it is the one failure
  path.
- **Not chosen: the front's buffer taken first** and kept for the next send. Every
  response would hold a buffer between two sends, a waiting event stream too, which is
  what "a waiting stream holds no buffer" refuses.
- The probe is `try_hold`'s: it asks the pool a second time only when none lies ready.
- The guide says: "two buffers of the response pool for each response with rooms that is
  under way, or it can be answered 503; five let one go at full speed."

**No rounds.** HTTP/2 lets the ready tasks run up to 16 times before an `io::write`, since
many handlers share its connection and each brings a few bytes. Here one handler has the
connection, and the loop sends when that one suspends:

- A handler that suspends to wait for something real (an event, a disk, a database) has
  nothing to add, so a round would only run others' tasks first.
- Several tasks of one handler, that write at the same time: the first write posts the
  wake, and those that were ready before it write before the connection runs. So what is
  ready together goes together, without a round.
- **What is given up:** a handler that writes a few bytes with `more`, yields, and goes
  on. Each piece is a send with a chunk line of its own, and a record over TLS. Over
  HTTP/2 such streams share packets. That handler yields without a need: `send_room` waits
  by itself when four buffers are on their way. The guide says to write on without an
  await. Build 3 counts its sends, so that the number is known; the loop has one place
  where a round could be added.

**2. The ends.** "Short": the handler ended without suspending, so all is known. "Long":
the connection has had control before.

| | Short | Long | Test |
|---|---|---|---|
| No length declared | head with Content-Length and all slices; one send when front and slices fit a buffer's worth (front, table and the copies of short slices share the front's buffer), else one for each buffer, with `more` | chunked: one chunk for each send, however many slices are in it; the last chunk and trailers ride with the last slices when these are still there | `small answer`, `long answer` |
| Four full buffers and no `send_room` more | the same, so it has its length, which text of that size has not | | `three buffers` |
| Length declared and met | one send | no chunks | `declared` |
| Declared, not met | what is there goes, then a close, as text today | the same | `short of its length` |
| Written past it | that write says false and the response fails: closed, before the head too, as text today; HTTP/2 resets the stream | the same | `past its length` |
| Keep-alive | the next request is read | the same | in each case |
| Close | `Connection: close`, and the end of the stream goes with the last send (`last_write`) | the same if the head hasn't gone | `close` |
| Trailers | chunked, still one send | with the last chunk | `trailers` |
| HTTP/1.0 | Content-Length | no chunks; the close ends the body | `http10` |
| HEAD | the head as GET's, with its length; no body byte, or the next answer is misread | the head as GET's, chunked; `send_room` then empty | `head, then a GET behind it` |
| 204, 304 | head alone, without a length | the same; set after a slice went: too late, as today | `late 204` |
| Requests behind it (pipelined) | read when this one has ended. A streamed answer is never held itself, as today | the same | `three at once` |
| Client gone, noticed by a send | connection ends | writes and flushes false, rooms empty, the handler ends by itself | `client gone` |
| Client gone in silence | | noticed by the next send. A handler of both kinds has its peer watch and hears it at once, as today | `mixed, client gone` |
| Graceful stop | all of it arrives | all that is written before the handler returns arrives | `stop with a tail`, `last word` |
| A throw | 500 or `failure_response`, whole | before the head the same, after it cut | `throws` |
| A slice's lease still out at the end | cut, as HTTP/2 resets | the same | `leased` |
| Body not read to its end | what is due goes first and chunked, since reading the rest can take `body_timeout`; what isn't due waits for it, and then has its length | the list goes first, with the last chunk and the trailers, and only then is the rest read: a client that waits for the end doesn't stall until `body_timeout` | `body unread` |
| `Expect: 100-continue`, body read | | the connection sends `100 Continue` before anything else, and never once the final head has gone; the reader then waits for the body, `body_timeout` at most | `expect`, `expect after a slice` |
| `Expect`, body never read | no `100`; the answer closes | the same | `expect unread` |
| Refused buffer, entry or frame | 503; 500 for a frame of the handler's own, as with text | an entry or a frame: cut. A buffer: cut when the handler asks for one and nothing of its own is on its way; a send goes on without (trailers need one) | `when any frame is refused`, `ends whole without another buffer` |
| Refused frame of the connection itself (its reads, a request's own) | connection ends without an answer, as with text | | `http_failure_test` |
| Refused frame of a write, over a stream whose writes have one (TLS) | 503. But the connection ends without an answer when an earlier answer that was held went with that write, since a 503 would be taken for it, and when it was a frame of TLS's own pump (two), since the stream has then ended | cut | `over TLS, whose write has a frame` |
| A room asked for while the pool has one buffer | lent at once when nothing is asked to go and nothing is being sent: the handler may still choose its status. Two rooms in hand before the first write, in a pool of two, are a 503 | waits for what of its own is on its way | `before the status is chosen`, `while an earlier answer is on its way` |
| A slow client, and a held answer in front | `write_timeout` for the held answer, and again for this one | the same for each send | `a write_timeout of its own` |
| `finish()` by the handler | needs one wake, since its answer is the truth about the send; still one send with its length | the same | `finish asks` |

"Cut" is what the table "What a cut is" says: a client must not take what it has for the
whole, and must not lose what it was given.

**3. The held answer of an earlier request (0052), and 0293's step 4a: they meet at one
place, and 4a comes first.**

- They meet when the handler of the next request first suspends. 4a wants the connection
  to have control there so that it can send what is held; this wants the same to send
  slices. Between a held answer and this one there is no other question: the held one goes
  in front of whatever is sent first, in the same send when it fits, as `send()` does
  today.
- **4a is built** (`respond_awaited`, `server_head.hpp`), and is step 1 of the loop
  above; rooms add steps 2 and 3 to it. `coro` needed nothing new: the task is started as
  the peer watch is, and awaited later (`connection::finished`).
- **In front of a streamed request the held answer goes before the handler begins,** since
  a text handler writes to the stream itself. That is one send more than the design had.
  With rooms the handler doesn't write, so there the held answer goes in front of the
  first slices again. The sender puts it there; `send_gather` doesn't today.
- **A handler that suspends before it has written anything** lets the held answer go
  alone, at once. It may be waiting for what the client does with that answer.
- When the held answer can't be sent, the handler's stop is requested, its end awaited,
  and nothing is sent after it. The same in the loop for every send: the handler may have
  taken the request's buffer meanwhile (`detach`), so what follows a cut reads nothing of
  `in` and drops nothing from it (`drop_request`).
- A handler that ends without suspending keeps the batch, in both.

**4. Copies.** What the program writes into the slice is no copy: a text's is.

| | Copies of ours above TCP | Then |
|---|---|---|
| A long slice, no TLS | **none:** a gather of front, slices and end | io_uring and IOCP: the system's. Native TCP: one into its send ring |
| A short slice, no TLS | one, into the front's buffer, behind head and size line | the same |
| Any slice, TLS | the two of today (the plain buffer, the record). TLS takes no table yet, so the ranges go one after another, which needs the repair noted at step 2 | `phase-16-copies.md` makes it one |
| Text, by a handler with rooms | one, into a room | the same |

- **A small answer is one send with its Content-Length:** the head in a buffer of its own,
  the short slices copied behind it, given away as one lease. It uses two buffers for a
  moment, where text uses one. The other way is a place for the head in front of each
  response's first room: no copy, but every room is smaller by it and the first slice
  written need not be the first in the buffer. The copy is of a small answer's bytes.
- **The border between short and long** starts at 1,024 bytes and is measured on io_uring
  and on the native stack. A table has eight ranges, so a send ends at the sixth long
  slice.
- **Not lent to TCP until its acknowledgment,** which a whole text buffer is today: 0294
  left it out until a user asks, and `send_room`'s four buffers would then wait for the
  client's acknowledgments and not for room in the ring. So over native TCP a long file
  from rooms has one copy more than the same file by `write(lease)`. To be counted.

**5. Programs without rooms: +0.** All of this is behind `if constexpr (roomy)`: the list
and the wait in the connection, the task around the handler, the body reader's question.
Text in a handler without rooms keeps its path to the byte.

| Witness | What it shows | Number |
|---|---|---|
| `http_hello` | buffered answers alone | `footprint.py diff`: 0 |
| `http_stream_hello`, new in the first commit, so that there is a before | a text stream; the one that can go wrong | 0 |
| `hello_web`, kvm-x86_64 and qemu-aarch64 | an image, on two architectures | 0 |
| `http_frames`, `http_frames_awaited`, `hello_web_memory` | frames on both compilers | budgets untouched |
| `sizeof(connection)` for a text handler | no field came | the same, as a `static_assert` in a test |
| `http_bench` under `insn.py` | small answer, stream | the same count |
| `http2`'s rooms program and `http2_hello` | what `room_list`'s level and counts cost HTTP/2 | 0 without rooms; with them, said |

With rooms, counted and written down: the handler's frames, the connection's growth, and a
small answer's instructions against `write(text)` (over HTTP/2 it is 700 to 800 more).
`connection::send` lies in the connection's frame under Clang, and an image's largest
frame class is 16 KiB: the sender for rooms is a coroutine of its own for that reason, and
a program with rooms is measured against that class at the first build.

**6. The shared suite of ends:** `vtr/http/testing/room_ends.hpp`, beside `rooms.hpp`. The
pages of `http2_rooms_ends_test` move there. A version gives a client with these: ask by
method and path; take at most so many bytes until told; break; wait until all is given
back; and the site's server, to stop it. "A window of 1,000 bytes" becomes "takes 1,000
bytes": HTTP/2 does it with its window, HTTP/1.1 with the simulated stream's `capacity`.

| | Cases |
|---|---|
| Move, 23 of the 29 | flush behind a cut slice; what goes at once, `more` by the rule above; flush when the client has gone; bad status; the stop with a tail, with a last word (two); a break under a flush and a finish; a finish while the transport is full; a handler of both kinds; a client that leaves in the tail; HEAD and 204 with a flush, without an end, HEAD's length (three); two flushes at once; a long line of waiters; gaps in any order; the returned byte; `failure_response` with a lease out, and with several buffers; the late 204; text that went with a slice; a throw after refused memory; a refused wait that was kept quiet |
| Stay in `http2`, 6 | `ending` and `stop` (two); the tail under `window_timeout` (two); a reset; a handler with an object for each request, which `http` doesn't have |
| From `http2_rooms_test`, which name no frame either | refused at any place; trailers; a slow client under `write_timeout` for each buffer; a quiet response holds nothing; waiters who don't use their turn |
| HTTP/1.1 alone | bytes on the wire: one send and its length for the sketch, one chunk for many slices; a HEAD and a late 204 with a request behind them; HTTP/1.0; close; the lengths; a held answer in front, with a handler that sleeps and one that waits for the client's reaction; three requests at once; the four `Expect` rows, one with a client that sends its body without waiting; the body unread; destroyed under a send |

The first commit moves them with HTTP/2 alone, and its count of cases and checks is the
same before and after. And a random test: pages of random writes, once as text and once as
slices, over HTTP/1.1; the bodies must be equal, and the client's parser finds the next
answer behind each. Text is the slow and plain way here, and it exists already. It draws
stops, slow clients, two writers and refused frames too, over every kind of handler, and
names for each kind which answers are right.

**Cases that the reader of this design named,** and the build that they belong to:

| Case | Build |
|---|---|
| The stop inside `body.read()`, then a last word; the stop in the drain behind a finished answer; the stop before the handler's first run; a last word with unread input, read slowly, on the native stack | the repairs, then 3 with rooms |
| Two tasks, one that flushes and one that writes behind it, over a stream that keeps what has `more`; then the second send is refused | 3 |
| A flush after all went with `write` | 3 |
| A held answer, then a handler with rooms that waits without having written | 3 |
| Every frame refused in turn while the handler reads its body | 3 |
| Pools of one to six buffers | 3 |
| HEAD and 204 with `more`, then a wait without an end | 4 |
| An earlier pipelined answer that must outlive a later cut | 4 |

**What of 0294 this rests on or changes.** Rests on items 0 to 8 and the table of what can
go wrong. Changes: the pass is the connection and not a second task; a slice written with
`flush` goes at the handler's next suspension, and only the awaited `flush()` before that;
a flush over HTTP/1.1 waits until the stream has the bytes, as HTTP/2's does; the stop
cuts none of its sends at once, and gives them one `write_timeout` together, as over
HTTP/2. The record says so for HTTP/2, and gets the sentence for both with the code.

**The order of the build.** After 0293's step 4 in `http2`. Step 4a is built. The repairs
to what the server does at a stop come before build 3, and the fresh reader gets the code
after build 4, with the random test green.

1. The suite of ends, moved, run by HTTP/2; `http_stream_hello`, and its numbers.
2. `room_list`: the level that was asked, and flushes that wait for their own count.
   HTTP/2 behaves as before.
3. The loop: start, send, wait; the small answer. The sketch, the lines and the file run
   unchanged, on the simulated stream, io_uring, native TCP and TLS. Frames, footprint and
   the +0 table here, not at the end.
4. `Expect`, HEAD, HTTP/1.0, the lengths, the ends of the table; the random test.
5. **The fresh reader again, now with the code,** before mutants and documents.
6. The border's measurement; guides; `room.hpp`'s "over HTTP/2 only for now".

**What is not known.**

| Question | Measured by |
|---|---|
| The border between a copied and a gathered slice | build 6 |
| What the handler's own task costs a small answer with rooms, now that Clang can't put it into the connection's frame | build 3, `insn.py` and the frames |
| Whether a file from rooms is slower than by `write(lease)` over native TCP | build 6, 4 MiB by both |
| Whether a client that waits for `100` sends its body when it gets the final head instead (RFC 9110 leaves it to the client) | curl, build 4 |

## The installs on the Linux computer (PostgreSQL, memcached, Rust, MsQuic)

The installs on the Linux computer (PostgreSQL, memcached, Rust, MsQuic). Unlock its
baseline and traces.

This and the next one wait: the owner, 2026-12-28, asked whether
that computer may get the installs: "don't worry about the linux lead right now."
Nobody asks again until the suite works on this PC.
