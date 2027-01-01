# QUIC's batches and levels: what is left of 0293's step 8

A proposal, with the counts it rests on (2027-01-01). Accepted by the lead the same day:
steps 1 and 2 now, 3 with 0293's step 6, 4 after a measurement, 5 afterwards. Steps 1 and
2 are built, and what they changed is at [the end](#steps-1-and-2-built): the sections
before it describe the time before them. The decision
is [0293](../../design/decisions/0293-more-write-and-flush.md), items 10, 12 and 14; the
part of step 8 that is built is HTTP/3's awaited flush ([its
table](phase-16-http2-levels.md#step-8-first-part-http3s-awaited-flush)).

**In short.** Small answers are as good as they can be: one datagram for ten streams that
write in one turn. What is missing is the batch: each datagram is a send of its own, on
every system, and the driver waits for it before it makes the next. Worth building,
smallest first: several sends on the way at once (Linux), HTTP/2's rounds for HTTP/3, the
card told once a turn (it belongs to step 6). Datagrams cut by the system or the card come
after a measurement. Larger datagrams save the most for a download and are an item of
their own.

## What was there before steps 1 and 2

**How it was counted.** A scratch program, not kept: `http3::server` with the pools of
`web::serve` (datagrams of 2,048 bytes, rings of 8,192 and 32,768), 100 requests at once
for a connection, a TLS stand-in, and our client. The client's window was far larger than
any answer, 2 MiB. Linux is `io_uring` and Windows IOCP, both over loopback, with a thread
for each side; the image is two `net::machine`s on a simulated cable, without an operating
system. GCC on Linux and for the image, Clang on Windows, datagrams of at most 1,200 bytes
(our default). Counts only, no times. The server's socket was wrapped, io_uring's own
counters were read, and `WSASendTo` was counted at its call. Each answer was asked for in
advance and written at a given moment, so the acknowledgment of the request isn't among
the rows of small answers. An answer given at once carries it: one datagram in all
(`web_server_units_test`).

Each row is the server's side for one pass. "Full" is within 24 bytes of the limit.

| Written | Level | Linux | Windows | Image |
|---|---|---|---|---|
| one answer of 200 bytes | `more`, `write` | 1 datagram of 260 to 262 | the same | the same |
| | `flush` | 2: 260, and 32 with the end alone | the same | the same |
| 3 writes of 50 in a turn | `more`, `write` | 1 of 215 or 216 | the same | the same |
| | `flush`, each awaited | 4: 112, 84, 84, 32 | the same | the same |
| 10 streams, 50 each in one turn | `more`, `write` | 1 of 856 | the same | the same |
| | `flush` | 2: 856, and 86 with ten ends | the same | the same |
| 11 streams, the same | `more` | 2: 856 and 112 | the same | the same |
| 10 streams, 20 pieces of 50, 10 ms apart | all three | 21, of 606 | the same | the same |
| 10 streams, 20 pieces of 50, no pause | `more`, `write` | 20, most of 606 | 21 | 21 |
| | `flush` | 21 | 21 | 21 |
| 1 MiB in writes of 16 KiB | `more`, `write` | 928 to 990, of which 896 full | 928 to 989, 896 full | the same as Windows |
| | `flush` | 964 to 1,004 | 1,086 | 1,087 |
| 1 MB in writes of 1,000 | `more`, `write` | 946, 857 full | the same | the same |
| | `flush`, each awaited | 1,001 or 1,002, none full | 1,001 | 1,033 |
| 32 connections (image: 6), one answer of 200 each, one moment | `more`, `write` | 32 to 38 | 32 | 6 |
| | `flush` | 64 | 64 | 12 |

**Nothing is lost in the image** once both sockets hold as many waiting datagrams as
`web::serve` asks for. In the first counts some 45 of each MiB were sent again, and the
busy streams took 16 to 27 datagrams. A new UDP socket of `net::machine` holds 8 datagrams
(`udp_sockets.hpp`), and the counting program had not asked for more: 334 were dropped at
its client's socket in a run (`udp_queue_drops`), and the server counted 334 lost. With
more places for the client alone, the server's socket dropped 1,255 acknowledgments; with
both, nothing. Who drives QUIC over a `net::machine` without `web::serve` has to call
`hold_datagrams` too.

**Calls.** One for each datagram, whatever the level. Nothing of ours joins datagrams: no
`UDP_SEGMENT`, no `sendmmsg`, no `UDP_SEND_MSG_SIZE`, and `net::system_network` uses IOCP
on Windows and not RIO.

| Written, `write` | Linux: `sendmsg`; `io_uring_enter` in all; `recvmmsg` | Windows: `WSASendTo` | Image: times the card was told |
|---|---|---|---|
| one answer of 200 | 1; 6; 0 | 1 | 1 |
| 1 MiB | 988 or 989; 1,026 to 1,042; 480 to 483 | 988 or 989 | one for each datagram |
| 32 answers of 32 connections | 32 to 37; 67 to 77; not counted | 32 | one for each datagram |

Over a whole run the card was told 9,222 times of 9,221 datagrams. The 6 enters of a lone
answer include the handler's timer and the client's acknowledgment.

**Acknowledgments alone.** The server sends none beside an answer, one or two in some
passes of 1 MiB. The client sends one for each second datagram, as RFC 9000 13.2.2 has it:
465 to 496 for 1 MiB.

**What sets the size of a batch.** A large answer waits for room: each acknowledgment
frees two datagrams, and the server has a turn for it. So 1 MiB took 451 to 482 turns
on each of the three, of two datagrams each. If all equal datagrams of a turn went as one
send, 989 sends would be 483. With `flush` after each 16 KiB, several acknowledgments were
read before a turn and it was 75 to 276 sends on Linux and 286 in the image, yet 530 on
Windows. On loopback the acknowledgments come as fast as we send; over a real
path they come in other bunches, which was not counted.

**What the levels change.** `more` and `write` nothing at all: `http3` hands each write to
QUIC with `io::flush` (`libraries/net/http3/src/response.cpp`), and its own level only
decides whether the handler waits. `flush` costs a datagram for each awaited one, and one
more when the handler ends right after it: the end goes alone.

**The tails.** 1 MiB in pieces of 16 KiB has 60 or 61 datagrams of under 50 bytes: 16 KiB
are 14 full datagrams and a few bytes, and the few bytes go because of that `io::flush`.

**Larger datagrams,** the same program with 1,452 bytes at most: 797 or 798 for 1 MiB on
Linux and in the image, instead of 988 or 989.

## What was asked for, and where it is so

| The owner's wish | So today | Not so |
|---|---|---|
| The layer with several callers is in charge, and a handler's `more` is always fine | Yes: the connection takes all that its streams have at its turn, and no level makes a handler's bytes wait for good | A raw QUIC stream's `more` holds a tail until a `write`, `flush` or end, past the turn (read in the code; `connection_test.cpp` has the case). That is the promise of a caller who is alone with its stream (0293 item 16), and it stays so (the lead, 2027-01-01) |
| Down with maximally coalesced packets | Ten streams of one turn share one datagram | Ready handlers that write again at once get no second turn: 20 or 21 datagrams of 606 bytes where 11 would do. HTTP/2 has its rounds for this. 60 tails for a MiB. At most 10 frames in a packet. 1,200 bytes where Ethernet takes 1,452 |
| And in big batches | No | One call, or one word to the card, for each datagram, and the next waits for it |
| At last, when nobody waits with bytes | Yes, and sooner: QUIC never holds anything of HTTP/3's past its turn | - |
| `flush` can't lie | Yes: the awaited one is true when the packets are with the socket | - |
| An idle server sends what it has | Yes: each row with a pause sent every piece in its own turn | - |
| Packets that have data ready ride on the same I/O | No | 32 answers of one moment: 68 enters on Linux |

## What I would build

Savings are worked out from the counts above and not tried. Bytes of an image are
estimates, guessed beside the 816 bytes that the last two repairs of HTTP/3 took; each is
measured at its first build.

| Step | Saves | Image |
|---|---|---|
| 1. Several sends on the way | Linux: 32 answers of one moment from 68 enters to about 37; 1 MiB from 1,029 to about 520. Windows and the image: nothing | 0: only for a socket that wants it |
| 2. Rounds for HTTP/3 | busy streams: 20 or 21 datagrams to about 11; 1 MiB: up to 61 of 989 | 300 to 600 bytes with a streaming handler, 0 without |
| 3. The card told once a turn | image: 1 MiB from 989 notifications to about 483; 6 answers of one moment from 6 to 1 | with step 6, whose bytes TCP needs too; 100 more for UDP |
| 4. Datagrams cut below us | Linux and Windows: 989 sends to 483 for 1 MiB. Small answers: nothing | 0 |
| 5. Larger datagrams | 989 to 798 for 1 MiB, everywhere, and as many fewer acknowledgments | 600 to 1,000 bytes |

### 1. Several sends on the way

The driver starts a send and makes the next datagram, for this connection and the next
one, without waiting. Up to 16 are on the way; before it looks at the socket it goes on,
and waits only when all 16 places are taken. io_uring hands all of them over in the enter
that it makes anyway. The places belong to the driver, one for each core, not to a
connection. A socket says that it gains by this, as one says today that it has
`receive_waiting`; IOCP and `net::machine` don't, and keep today's code to the byte.

| While sends are on the way | What happens |
|---|---|
| one is refused, no room | its connection hears `datagram_held` and its turn is kept, as today. Those made after it have gone or not; each says so itself |
| one is refused for good | `missed` for its connection, as today |
| its connection ends, and the slot has a new one | the place has the connection's generation: the answer is dropped |
| a handler waits in a flush | `sent` comes when the last send of that turn has its answer, not when the turn ends. Else the flush lies |
| the server's stop | no new ones; the loop ends when those on the way have ended, as it waits for one today |
| the driver is destroyed | only after that; the places lie in its frame |
| no buffer for the next datagram | the turn is kept (`held`); a send that ends gives a buffer back and wakes the driver, sooner than its 1 to 16 ms |
| all 16 taken | the driver waits for the first to end. The kernel bounds it: a UDP send ends when it is copied |
| two change places in the kernel | allowed: QUIC puts them in order. Three places or more and it takes them for lost, so a test counts what is sent again |
| a farewell or a reply to a stranger | goes behind them, and is waited for as today |

This is the step to begin with: it serves the many small answers that a server mostly has.

### 2. Rounds for HTTP/3, as HTTP/2 has them

`http3` passes the handler's level to QUIC. A turn that has sent bytes of `more`, and
nothing that may not wait, keeps the short last datagram back and lets all that is ready
run once, at most 16 times and only while each round brings bytes; full datagrams go at
once. Then it goes: no `more` holds past that. This is 0293's "dry" for the streams of
HTTP/3. A raw QUIC stream's `more` stays its caller's promise (item 16).

| While a datagram is kept back | What happens |
|---|---|
| a handler writes with `write` or `flush`, or ends | it goes now, with what is there |
| the round brings nothing | it goes |
| 16 rounds | it goes |
| an acknowledgment or a credit is due, or a probe | it goes, with them |
| a datagram comes from this client or another | it is read before the round begins, and its connection has its turn |
| the window or the congestion window shuts | what fits went already; the rest waits for the window and not for a round |
| the stream is reset, or the connection ends | its bytes are taken out, as before a packet is made: nothing is made yet |
| the server's stop | no round after it: it goes |
| another connection is ready | its turn comes first, and the round is the same: one pass over all that is ready |
| a handler computes for long | the datagram waits for it, as HTTP/2's does; `flush` before it |

### 3. The card told once a turn

Step 6 of 0293 gives the card's driver a send with a level and one call that tells. UDP
then passes `more` for each datagram of the driver's pass but the last. Built alone it
would be a second path beside TCP's, so it waits for step 6. That step also wants the item
"A datagram that the card refuses" in [the
details](phase-16-details.md#a-datagram-that-the-card-refuses): ask for room before the
packet is made.

| While frames are queued and the card isn't told | What happens |
|---|---|
| the pass ends, or 64 frames wait | it is told |
| the ring is full | it is told, then the frame is refused |
| a flush on any connection | told before `sent` |
| the loop wants to sleep | it can't: `next_deadline()` is "now" while a frame is untold (0293 item 15) |
| the driver stops, or an answer is the last | told by the end of the stack's `poll()` |

### 4. Datagrams cut by the system: after a measurement

`UDP_SEGMENT` on Linux, `UDP_SEND_MSG_SIZE` on Windows (`rio` has it, IOCP's socket not):
one send for the equal datagrams of a turn. With step 1 in place it saves no enter on
Linux, only work in the kernel, two datagrams at a time. So it is measured first, in
instructions for a byte, by a program that sends pairs both ways. I expect it to be worth
it on Windows, where each `WSASendTo` is a call, and wouldn't build it for Linux unless
the pairs show it.

| One send of several datagrams | What happens |
|---|---|
| it is refused | none went: all its packets count as missed. Today one is |
| the system can't cut (an old one, or a path that forbids it) | asked once at the start; an error later turns it off for good, and the packets go again one by one |
| sizes differ | only the last may be shorter; a probe, or another address, begins a new one |
| two paths, or the limit before an address is proven | one send has one address; the limit is counted as each packet is made, as now |
| no large buffer | single ones, as now |
| a flush | waits for the whole send |

### 5. Larger datagrams: an item of its own

A probe of the path, as RFC 9000 14 and RFC 8899 describe it: 1,200 until a larger
datagram was acknowledged. A larger default without that would leave clients behind a
tunnel or a smaller link without an answer. What follows is the design, Claude's where no
RFC is named; "Built" below says what is there.

**What it saves**, counted on Linux at the code of b90071a61, with `max_datagram_size` set
from the start and so without the first round trip at 1,200; the server's datagrams:

| What is sent | 1,200 | 1,444 | 1,452 | 1,472 |
|---|---|---|---|---|
| 1 MiB in pieces of 16 KiB, `more` | 903 | 747 | 743 | 732 |
| the same, `write` | 919 | 762 | 761 | 735 |
| the same, `flush` | 1,006 | 794 | 770 | 829 |
| 1 MB in pieces of 1,000, `more` | 862 | 713 | 709 | 699 |
| the same, `write` | 882 | 730 | 728 | 702 |
| ten busy streams, 20 pieces of 50, `more` | 10 | 9 | 8 | 8 |
| the same, `write` | 21 | 20 | 20 | 20 |
| one answer of 200; 8 or 10 streams of 50 in a turn | 1 | not counted | 1 | 1 |
| the client's, for the first row | 453 | 375 | 373 | 367 |

So 17 to 19 % fewer for a file, both ways, and nothing for small answers.

**One size, 1,444.** It is what an IPv6 datagram has on a link of 1,492 (PPPoE), and fits
IPv4 there too. 1,452 saves 4 datagrams of 747 more and fails for everybody behind such a
link; 1,472 would need the address family. A path that takes less than 1,444 (a VPN of
1,420) stays at 1,200: RFC 8899 5.3.2 allows few sizes, and a second one costs such a
client three more lost probes before it gains. To be added when somebody counts such
clients.

**What the systems do** with a datagram larger than the path, counted in a network
namespace (links of 1,400, and a route that says 1,400), and asked of Windows:

| System | Today | With the option |
|---|---|---|
| Linux, IPv4, IPv6 and mapped | 1,444 over a link of 1,400 goes in two fragments and arrives: a probe would be acknowledged falsely | `IP_MTU_DISCOVER` and `IPV6_MTU_DISCOVER` at `PROBE`: the link refuses it (`EMSGSIZE`); past the link it goes whole with DF, whatever the route says |
| Windows | `IP_DONTFRAGMENT` and `IPV6_DONTFRAG` are 0 | the same two options are taken at `PROBE`, and both then read 1. What goes on the wire was not looked at |
| our stack | whole with DF up to the path MTU that it knows, else fragments; `set_dont_fragment` refuses instead, also by what an ICMP message said, down to 576 | missing: refused by the link's size alone. RFC 8899 4.5 asks for that; `set_dont_fragment` would let a forged message stop datagrams of 1,200 |

So a socket gets one optional member, `never_fragment()`: every datagram goes whole or is
refused, by the size of the link alone. False, or no such member: no probe at all.

**Each event.** "Large" is over 1,200; the clause is RFC 9000's where none is named.

| Event | What happens | Clause | Its test |
|---|---|---|---|
| the handshake, Initials, Retry, CONNECTION_CLOSE before the end of it | 1,200; no probe before the handshake is confirmed. There is no 0-RTT here | 14.1, 14.3.1 | sizes of all datagrams of a handshake |
| a connection with small answers only | no probe: the first is due after 16 full datagrams, and goes only when stream bytes wait and the window has room. So no timer, and never alone | 8899 5.1.1 (MAY) | one answer, and a hundred small ones: the same datagrams as today |
| the probe | PING and PADDING, 1,444 bytes; counts in the window; one at a time | 14.4; 8899 3 (4) | its frames and size |
| it is acknowledged | datagrams made from then on are 1,444. The window in bytes stays; only its step and its minimum follow | 8899 3 (7) | the window before and after; the next datagram |
| it is lost | no congestion event, no part of a run of persistent congestion, nothing to send again; the next one with the next bytes, a round trip later at least. After three: 1,200, and again after 600 s, when there is something to send | 14.4; 8899 3 (7), 5.1.1, 5.1.2 | the window unchanged; three, then none for 600 s |
| it is lost with all behind it (PTO) | the PTO as today, but the oldest bytes go again and not the PING | 9002 6.2.4 | the PTO's packet has bytes |
| an acknowledgment comes after it was given up, twice, or out of order | nothing: its record is gone. The next one tells | 8899 3 | late and doubled |
| its record is pushed out (ring full) | counts as lost | 0063 | a ring of a few records |
| the path takes less later (a black hole) | three large ones lost, all sent after the last large one that was acknowledged, and a smaller one behind them was: 1,200, what was lost goes in small ones, and the search begins again. At the third such fall the next probe waits 600 s | 8899 4.3 | a line that begins to drop over 1,300: the file arrives; how long it stood |
| all on their way are large and lost | nothing is acknowledged, so no loss is seen: a PTO's packet is at most 1,200, and its acknowledgment shows the others | 8899 4.3 | the same, in the middle of a file |
| ordinary loss takes large ones | no fall while a later large one is acknowledged. When only a small last one is: a false fall, mended by the next probe | | 1,000 seeds over a lossy line, old and new |
| the peer moves to another host | 1,200 and a new search; also on the way back to the proven one, whose window and RTT are kept | 14.2, 9.4 | both ways |
| only its port changes | the size stays: it is the two addresses' | 14.3 | |
| a path not yet proven (the 3x limit), or a challenge is owed on it | no probe; the datagram with the challenge is at most 1,200, so that only the address is judged | 8.1, 8.2.1 | |
| the client moves itself (`migrate`) | 1,200 from the switch on, and a new search | 14.2 | |
| the peer's `max_udp_payload_size` is less | it is the probe's size when over 1,200, else no probe | 18.2 | 1,300 and 1,200 |
| the pool's buffers are smaller | the probe is as large as the buffer, or there is none | | a pool of 1,300 |
| a larger link (jumbo) | not sought: the pool's buffers are 2,048 | | none |
| a message says "too big" | not read, neither by us nor by the socket's system | 14.2.1 (MAY) | |
| the system refuses a datagram (the link's own size fell) | as one that was lost: the probe, or three large ones. Linux's and Windows' sockets throw it, which ended `serve` for everybody until the driver took it for a lost one. A refused probe is no `missed` for its connection: it has nothing of a stream in it, and a flush of the same turn is true | | a socket that throws `message_too_long`; `quic_small_link_test`, over the kernel's sockets and a link of 1,400 |
| the connection ends | no probe any more: its CONNECTION_CLOSE would go in one, and not arrive | 10.2 | a close with bytes that wait, over a line of 1,200 |
| a flush waits | not for the probe, also when the socket refuses that one: it has no stream bytes. For a refused large one that has some, until they are acknowledged | | both in `http3_flushed_test`, with a socket that says it and one that throws it |
| large ones arrive in one direction only | each side searches for itself: one sends 1,444, the other stays at 1,200 after three probes | 14.3 | both files arrive |
| one in three of the large ones arrives (a tunnel with more than one way) | it falls and rises, and after the third fall waits 600 s | 8899 4.3 | see "Built" |
| bytes held by `more` when the size rises | fewer than now fill a packet stay held until the flush, as promised | | |
| a peer acknowledges a probe that never came | it harms its own connection, and gets a fall | | none |
| somebody on the way drops only large ones | 1,200 after three falls: slower, never stopped | | the black hole's |

**What a program pays that does not want it:** one pointer in `connection_memory` (8 bytes
for each connection) and the tests of it. The state, some 56 bytes, lies in the memory of
who asks, and with it the table of the functions, as `connection_pools` does it: who never
names it links none of them. Its counters are in the same state. Measured on x86-64: 407
bytes of `hello_web`, which does not ask for it (a null test at ten places, with a call
behind most; 100 to 200 had been estimated), and 1,060 more for who does, which makes
1,467. The whole step is 798 bytes of `hello_web`: with the 407 the tail rule's 231 and
the repair's 160. An image without HTTP/3 has the same bytes as before. The repairs after
the reader (F1 to F4, below) bring 199 more: 997 on x86-64, and 1,280 on AArch64.

The 407 are code in an image that doesn't ask, against pay-for-use. The lead accepted them
(2027-01-01): a connection that is a template on the option would have none, and isn't
worth it. They end for the images with HTTP/3 when netstack has `never_fragment()` and the
images ask. Then `hello_web` is counted again, and if an image with HTTP/3 remains that
can't ask, this is decided again.

**What needs others' files:** netstack's `never_fragment` (an image gains nothing before
it), and passing it on in net-config. `next_datagram` needs no change: the buffer that it
lends already bounds the datagram.

**Judged by another QUIC** (2027-01-01): curl 8.24.0 with ngtcp2 1.26.0 against a
`web::serve` with `web::h3{}`, on Linux over loopback in a network of its own, the sizes
taken from a capture, one run of each. Every body of 2,000,000 bytes was right, both ways.

| The server | Download: its datagrams | of 1,444 | Upload: its datagrams | largest |
|---|---|---|---|---|
| `web::h3{}` | 1,014 | 986 | 751 | 1,200 |
| `web::h3_in_small_datagrams{}` | 1,299 | 0 (1,287 of 1,200) | 746 | 1,200 |
| `web::h3{}`, loopback's MTU 1,400 | 1,651 | 0 (1,639 of 1,200) | 910 | 1,200 |

In an upload the server sends acknowledgments and a short answer, so it asks for no larger
ones. With the MTU of 1,400 no larger one is in the capture, which fits a system that
refuses it at the send: a probe lost on the way was not tried with curl. Neither h3spec
nor the interop runner is installed here, and neither has judged it.

**Built** (2027-01-01) in quic (`larger_datagrams`), with `never_fragment()` on Linux's
and Windows' sockets. All simulated, 2 MB or 200 KB from the server:

| What | With | Without |
|---|---|---|
| a path of 50 ms that takes 1,300 from datagram 60 on | stood 149.0 ms, with one PTO | |
| the same from datagram 100 or 200 on | stood 50.0 ms | |
| one in three of the large ones arrives, 2 MB, 100 seeds | 1,646.9 ms; 1.65 falls, 3 at most | 1,170.0 ms |
| 2 % lost, 200 KB, 100 seeds | 312.9 ms, 155.5 datagrams, no fall, 1.02 probes | 347.2 ms, 180.6 datagrams |

On Windows the option was seen to be set; what goes on the wire was not looked at.

**Part-filled datagrams of a long answer.** `web::serve` on the made-up network sent a
page of 300,000 bytes in 260 datagrams, and in 275 with small ones: 5 % fewer, where the
table above has 17 to 19. Of the 260, 116 had 1,444 bytes and 76 had 956. The send ring
(32 KiB) is full, each acknowledgment frees the 2,400 bytes of two datagrams of 1,200, and
these go at once as 1,444 and 956, whose acknowledgment frees 2,400 again. At 1,200 they
were two full ones, which hid it. A delay does not make it go away. Counted over a link of
100 Mbit/s, a page of 300,000 in one piece; datagrams, and the milliseconds that it took:

| Ring | Client's window | One way, ms | 1,200 before | 1,200 after | 1,444 before | 1,444 after |
|---|---|---|---|---|---|---|
| 32,768 | 131,072 | 0.1 | 272, 25.9 | 258, 25.8 | 263, 25.9 | 221, 25.7 |
| | | 5 | 272, 107.1 | 258, 107.2 | 263, 107.2 | 221, 107.8 |
| | | 50 | 275, 1,052.0 | 258, 1,052.1 | 254, 1,052.1 | 221, 1,052.7 |
| 65,536 | 131,072 | 5 | 263, 68.0 | 260, 68.0 | 226, 68.1 | 223, 68.1 |
| 32,768 | 32,768 | 5 | 275, 178.1 | 273, 178.1 | 230, 178.3 | 228, 178.3 |
| 65,536 | 16,384 | 5 | 323, 339.2 | 290, 339.2 | 274, 330.1 | 242, 330.1 |
| 16,384 | 131,072 | 5 | 288, 189.3 | 288, 189.3 | 269, 198.1 | 269, 198.1 |
| 8,192 | 65,536 | 5 | 381, 380.4 | 381, 380.4 | 297, 372.6 | 297, 372.6 |

So the end of a piece that the ring cut short waits for what its writer brings next
(`connection::tail_waits`). Its table:

| Event | The tail | Its test in `quic_shared_packets_test` |
|---|---|---|
| a flush, the end, or a write that fits, behind it | goes at once | "stays until its writer adds to it" |
| bytes before it whose flush was taken whole | go at once, and the tail with them: a promise that was given isn't taken back | "whatever is written behind them"; "as soon as the congestion window lets it" |
| a later tail, when those bytes are sent | stays, as any | "once a flush's bytes are sent" |
| it is the end of a flush that the ring cut | stays: the call took a part, and the promise is the whole write's | "fills the buffer again and again" |
| its stream is reset | there is none, and nobody is asked to let it go | "a reset stream has no tail" |
| the writer hears of room and writes nothing | goes at the next turn | "has heard of room and adds nothing" |
| the writer neither asks nor writes | goes when fewer than 17 packets' bytes are left of the stream | "goes without its writer" |
| all before it is lost | goes after the probe timeout and its acknowledgment | "though all before it is lost" |
| the peer's window leaves less than a packet behind it | goes at once: an acknowledgment opens no window | "nor where the peer's window ends" |
| another stream sends | doesn't hold that up; room in its packet takes the tail along | "stays until its writer adds to it" |
| the server stops (`release_held()`) | goes at once | the same |
| the ring holds less than 17 packets | goes at once | "does not stay in a short buffer" |

**Why 17 packets.** With 3 as the limit, as for who writes for all streams, a ring of
8,192 needed 258 datagrams and not 381, but the page took 420.2 ms and not 380.4 at 5 ms
one way, and 521.7 and not 372.6 with large ones. The round trip empties such a ring, and
the tail's part of it then carries nothing. Who shares packets (the HTTP/3 server) keeps
its 3: it had them before, also in a ring of 8,192, and its rings for long answers are
32,768.

The gain in the row of 65,536 and 16,384 comes from another repair: a stream that reached
its window sent STREAM_DATA_BLOCKED in a datagram of 32 bytes of its own. It goes in the
packet of the window's last bytes now, where it fits.

`web::serve` sends the page of 300,000 bytes in 224 datagrams with both repairs, and in
265 with small ones: 15 % fewer (`web_server_h3_test`).

With loss nothing is gained or lost in time. 200,000 bytes in one piece from a ring of
32,768, 10 ms one way, 1,000 seeds, the mean in ms before and after (a ring of 8,192 gives
the same to 0.1 %):

| Lost | 1,200 before | 1,200 after | 1,444 before | 1,444 after |
|---|---|---|---|---|
| 2 % | 381.6 | 380.6 | 348.0 | 349.8 |
| 10 % | 1,268.3 | 1,256.7 | 1,079.6 | 1,085.2 |
| 25 % | 8,797.9 | 8,799.4 | 7,738.9 | 7,741.8 |

**What it found.** A stream could stand still for good when lost packets came again in
another size: the receiver remembers eight ranges, and a ninth gap threw away bytes in
order too. It keeps the eighth for these now, and a sender's second PTO sends the first
missing bytes and no other range of the stream: with the oldest packet's bytes beside them
it stood still again, when a peer with 7 gaps had no place for those. Clients that share
few rings gain by it too, for bytes in order need a ring only for a moment: of 20 clients
at one free ring (`quic_shared_rings_test`, one seed each) 14 were done within a minute
with 2 % lost and 20 are now, after 17.5 s; with 5 % it was 19.3 s and is 0.7. Without
larger datagrams it never came (0 over 3 s). A download of 100 KB before and after, 1,000
seeds, the mean: 146.2 and 146.2 ms with 2 % lost, 454.3 and 454.4 with 10 %, 3,245.5 and
3,241.6 with 25 %.

### What is left of step 5, in order

Paused on 2027-01-01 on the worker's branch, which is not on main. A fresh reader read it
before the last repairs. Its findings' state; each repair has a test that was red before:

| Finding | State |
|---|---|
| F1: a stall behind 7 gaps, the second PTO's packet has a range that the peer drops | repaired (`quic_timing_test`, two cases). The count over lossy seeds is not done: step 1 below |
| F2: a flush waits a round trip for a refused probe | repaired (`http3_flushed_test`, two cases) |
| F3: bytes whose flush was taken whole wait behind a later cut write | repaired (`quic_shared_packets_test`, three cases); 0293's table says what of a cut flush stays |
| F4: a reset stream counts as having a tail | repaired (the same test) |
| F5: after 16 full datagrams and before the probe, each datagram with an ACK alone costs a walk over the streams (`has_eliciting`) | left as it is: `add_stream_frames` walks them too, and passing on what `send()` knows was not tried |
| not shown: a refused probe in a client's `run`, and a real socket | `quic_small_link_test`; the connected socket is an item in the details file |

1. 1,000 lossy seeds before (874b1d60f) and after F1, 200,000 bytes, rings of 32,768 and
   8,192, as in the table above, and whether any seed stops sooner. Two runs were stopped
   at the pause without a number, after more than five minutes: one ring at a time.
   Then look at seed 140, which did not complete its handshake: another thing than F1.
2. Ask whether the 199 bytes are right; more than 150 were to be reported.
3. The search for larger datagrams in `quic_on_demand_fuzz` too, as `quic_connection_fuzz`
   has it (an input that begins with `L`), then a minute of both.
4. What has not run since the repairs: `web-server`'s tests, the kvm-x86_64 tests of
   `hello_web`, the 32-bit probes, windows-clang, and on linux-clang and linux-asan all
   but `quic_small_link_test`.
5. `readme_image.py measure --build --check`, `insn.py`, the frames' outputs,
   `check.py gate quic,http3,web-server --only release,lint`, `ci.sh deps`, and
   `mutate.py --unproven` over the specs of quic, http3 and web-server.
6. Ask about merges, merge `origin/main` with the out-of-memory batches in it, HTTP/3's
   tests of web-server again, `check.py done`, the report.

## Not worth building

- **More than 10 frames in a packet.** Each place is 24 bytes in each of a connection's 64
  packet records: 10 more are 15 KiB a connection, 150 MB for 10,000. It saves one
  datagram when 11 to some 20 streams write small pieces in one turn.
- **`sendmmsg`.** io_uring does the same with step 1, without a second way to send.
- **Waiting a little for more acknowledgments,** so that a turn has more than two
  datagrams. A timer in the way of each large answer, and 0293 item 12 refuses one.
- **Fewer acknowledgments from the client** (an extension). It is the client's choice, and
  what we would save is a read.
- **RIO for `net::system_network`,** for this reason alone: its deferred sends save calls,
  but it drops what finds no buffer, and step 4 gets the same from an ordinary socket.
- **Joining a flush and the end behind it.** The flush said true, so its bytes are gone. A
  handler whose last write is a flush pays one small datagram; a plain last write and the
  return cost none. That is a sentence in the guide.

## Steps 1 and 2, built

The same program and the same counts, for datagrams of 1,200 bytes, server's side.

| Written | Level | Before | After |
|---|---|---|---|
| 32 connections, one answer each, one moment: enters | `write` | 68 | 38 |
| 1 MiB in writes of 16 KiB: enters | `write` | 1,026 to 1,042 | 142 to 172 in four runs |
| 10 streams, 20 pieces of 50, no pause: datagrams | `more` | 20 or 21 | 10, 9 of them full |
| 1 MiB in writes of 16 KiB: datagrams | `more` | 928 to 989 | 903, 900 full |
| | `write` | the same | 918 to 923 |
| 1 MB in writes of 1,000: datagrams | `more` | 946, 857 full | 862, 860 full |
| | `write` | 946 | 877 to 886 |

With `more` the datagrams are the same on Linux and in the image. One small answer is one
datagram, as before. With `flush` nothing changed. Our own instructions for 20 rounds of
32 answers went from 1,783 million to 1,745, 2 % fewer (callgrind, which doesn't count the
kernel's).

Four things differ from the tables above:

- **The bytes.** `hello_web`'s code is 3,312 bytes larger on x86-64 and 2,048 on AArch64,
  not 300 to 600. Of the symbols' 3,329 on x86-64 QUIC has 2,510: to say whether a
  connection holds bytes and whether they fill a packet takes 1,179, the loop that serves
  576 more. An image without HTTP/3 (`hello_minimal`) has the same bytes as before.
- **The places.** `serve`'s frame has 1,344 bytes more on io_uring (1,472 over IPv6), and
  each place makes a frame of up to 296 bytes at its first use and keeps it. No datagram
  buffer is held while nothing is on its way. A driver that is destroyed with sends on
  their way is allowed after all: the socket keeps the buffer of an abandoned send until
  the system has done with it (`uring_test`).
- **The end of QUIC's buffer.** A stream's buffer of 8,192 is 7 full datagrams and a tail.
  The writer waits for room, so no task is ready and no round would come: the tail stayed
  behind alone. It waits now for the acknowledgments that give the writer room, when at
  least two packets of its stream are before it, so that the client acknowledges at once
  (RFC 9000 13.2.2), and only where the client's own window has room to fill its packet.
- **16 rounds** are counted from the last time that all went, as HTTP/2 counts them. So
  streams that always have more have one datagram in 16 rounds that isn't full.

**Who goes next.** The driver suspends for a round only when everybody waits and nothing
has come:

| A connection is | Another is ready | A datagram waits | Nothing |
|---|---|---|---|
| ready | by turns | its turn first, then at most 64 turns until the next look | its turn |
| waiting for a round | the other's turn first | it is read first; after 16 in a row the tasks run once anyway, which is its round | the round, then its turn |
| waiting for its own datagrams to go | the other's turn first | it is read first | the driver waits for a datagram; the last answer ends that wait |
| without a buffer, while sends hold them | the same for all | it stays at the socket | the first answer gives a buffer back |

Before each round the socket is asked once whether something has come (`recvmmsg` on
Linux). For ten busy streams that is 22 to 25 questions and not 10, 5 to 8 canceled
receives and not 2, and 21 or 22 enters and not 17 to 20, for 20 pieces of each. A MiB
gains by the same rule: what comes while a turn's datagrams go is read before the next
turn, so 76 to 88 turns send what 440 or more did, and 462 to 482 enters became 142 to
172. Windows' and the image's sockets can't be asked; there the wait for a datagram,
ended at once, is the round.

Callgrind's run had 97 receives a round after step 1 and 75 before. They were no canceled
ones. Under callgrind the old server needed longer than 0.1 ms between two looks, so 23 to
25 of its 32 datagrams came by `recvmmsg`, which the count of receives doesn't show. At
full speed both have 97: the server's 32 with a datagram and one without, and the 32
clients'.

Left as it is: a client whose window is smaller than the answer (8 KiB) gets one small
datagram at the end of each window; no credit would be there for more.

## What is not known

| Question | What would show it |
|---|---|
| Whether fewer enters make the kernel's part of an answer cheaper, and by how much | a measurement in a quiet window |
| How acknowledgments bunch over a real path, and so how large a batch gets | the same counts between two computers |
| Whether RIO or IOCP with `UDP_SEND_MSG_SIZE` cuts sends below the card | a counter of the card's packets |
| What a browser does: it acknowledges less often than each second packet | a trace of one |
