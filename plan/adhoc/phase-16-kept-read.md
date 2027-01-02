# The watch that becomes the next request's read

Row 3 of [what a request asks io_uring for](phase-16-enters.md), decided by the lead
(2026-12-31), in place of its row 2. "The read" is the one that waits while a handler runs
and that nobody cancels any more. A reader walked the first design on 2027-01-01; the lead
then chose the small version that is described here.

- [x] A read that is under way owns the buffer that it writes into ("Who owns the
      buffer"): it was a fault of the watch, of the body's reader and of the drain behind
      a last answer (`http_abandoned_read_test`).
- [x] Over TLS a canceled read leaves an answer that is on its way whole ("The server
      stops"), in `tls-stream`.
  - [ ] Not when the peer has also ended its side, or sent more than `in` holds, behind
        that KeyUpdate: there is no transport read for the cancellation to end, so it ends
        the output as before. **The server's stop cuts such an answer** when `http` has
        handed all of it to TLS and waits for the next request; the idle limit does the
        same. Seen in the simulator, a client with 12 KB read of 48,000 or 50,000 bytes:
        the rest never came, with the kept read and at c04e42431 before it. While `http`
        still writes the answer, it arrives whole (52,000 to 62,000 bytes,
        `http_kept_read_streams_test`): the stop then flushes before it cancels. Only a
        client that does all of this to itself is hit. Why it isn't
        repaired in `tls-stream`: a cancellation may not resume the reader itself, only a
        completion of the transport can, and the one operation under way is the pump's
        write. A read would return at once where the input has ended, and where `in` is
        full there is no room for one. It would need a new ability of every stream, to
        wake its caller from its own loop.
  - [x] Over https a client that asks, ends its side and then reads slowly gets its whole
        answer, over HTTP/1.1 and HTTP/2 ("The close waits for the stream";
        `http_kept_read_streams_test`, `http2_held_test`, and both over native TCP in
        `web_server_last_word_test`).
  - [ ] HTTP/2's server finishes no answer whose handler still runs when the client ends
        its side: it takes that for the client's leaving, as it always did. In the test
        the text of 50,000 bytes and more came, and its END_STREAM didn't. HTTP/1.1
        finishes it. A hazard in `http2`'s README; no browser ends its side so. To do it,
        the loop would go on without a read until no stream is open.
- [x] The stream contract has a read that waits through many writes, on every stream
      (`read_through_writes`, in both suites): the simulated streams, native TCP,
      `uring::tcp_stream` and `tcp_exchange_stream`, IOCP, RIO, TLS and the two UARTs. None
      of them had a fault there.
- [x] TLS's own `in` has an owner too: the pages of a connection of `tls::connect` and of
      `web::https`, and the slot of `web-host`'s server, go back when the system's last
      read has ended, and are wiped (`tls_stream_abandoned_test`, and a case each in
      `tls_connect_memory_test` and `web_server_last_word_test`).
  - [x] `web-host`'s slot has its test, and is wiped (`host_https_slot_test`).
- [ ] A connection that is destroyed while it *writes* can leave the system with memory
      that is somebody else's: what a handler gave to `write_borrowed` or `write_gather`,
      and the slices of a handler with rooms on a stream without `write_gather`
      (`by_range`), which go back to the pool at once. Owned sends are safe. Judged
      (2027-01-01): the slices are ours, so they get an owner as the read's buffer has one,
      or go as the lease itself; small, and only a program that destroys a connection's
      task in the middle of an answer needs it, which none in the tree does. A handler's
      own memory can't be kept by us: it stays a sentence in the README, which has both
      until then.
- [x] The read is kept over HTTP/1.1, where nothing is in the way (`http_kept_read_test`,
      and over TLS, an exchange stream and io_uring's sockets).
- [x] A quiet connection gives its read buffer back, and TLS's block ("Tens of thousands
      of quiet connections"; what it brought: "What came back").
  - [ ] `http`'s own read buffer isn't wiped when it goes back: over TLS it held opened
        requests. `http` doesn't know how much of the 16 KiB was written; to wipe all of
        it gives memory to pages that nobody touched, and a mark is work for every read of
        a busy connection.
  - [ ] An alert or a KeyUpdate that fits the small `in` wakes the connection, which takes
        its 64 KiB for it. What a record holds is known only when it is opened, and that
        needs the large part today.
  - [ ] The table of "What came back" on Windows, over http and https: not taken. Counted
        there is only the price of a give-back (a 64 KiB run 3.79 us alone, 2.20 us each
        when 16 go in one call).
  - [ ] With `web::h2` in the clear, a client that connects and says nothing holds the
        16 KiB for its first bytes until `times::silence`.
  - [x] `hello_web` is 144 bytes of .text larger on kvm-x86_64 and none on qemu-aarch64:
        the page heap's free, which no longer walks its free runs at each empty chunk.
  - [x] The web server's test of a server without memory is gone (decision 0295): nothing
        turns the quiet time off for it any more.
- [x] Then HTTP/2's connection: its 109 KB are 1,264 bytes. Each open stream has its
      memory from a pool, as many as the client opens; a head is decoded in a block of the
      pool that goes back before anything is awaited ("HTTP/2's connection").
  - [ ] Over https a quiet connection still holds 103 KiB, where one of HTTP/1.1 holds 20:
        its input buffer and TLS's block go back only with a read that lends nothing (the
        next item, or 0297's step 5).
  - [ ] A small request costs `http2::connection` 275 instructions more (3,421), and a
        hundred streams at once 2.2 % more with server and client: two blocks taken from
        the pool and given back, and the tree. One stream alone costs 0.9 % less.
  - [ ] HTTP/3 and QUIC still have a number of streams from a template.
  - [ ] A request that the server answers before its body has ended earns nothing back for
        `reset_budget` when the body then ends, as it always was: `end_local` notes an
        answer only on a stream whose request has ended. So 200 resets in the life of a
        connection with such answers alone end it.
  - [x] A reader's two findings: a SETTINGS that changes the initial window, and a GOAWAY,
        go over every open stream, which a peer has for nothing only 16 times now; and the
        newest 116 resets stay remembered, as before the change, not 16.
  - [x] On kvm-x86_64 `hello_web` is 672 bytes of .text larger, `shop_uefi` 2,400 smaller.
- [ ] HTTP/2, only once its three conditions have an answer ("HTTP/2, not with this").

## What it saves, counted

One request with one question to a second connection, whose answer takes 100 us, over
loopback on 2027-01-01. 5,000 requests each, one client, a program by hand (not in the
tree): once with the watch canceled, once with the one read that stays. `http` itself was
counted the same way, on Windows before and after the change, and makes the program's
calls.

| For each request | receives | sends | cancels | `io_uring_enter`, or asks of the port | all calls |
|---|---|---|---|---|---|
| io_uring, canceled | 3 | 2 | 1 | 5.00 | 5 |
| io_uring, **stays** | 2 | 2 | 0 | 4.00 | **4** |
| io_uring, `http` itself, **after** | 2 | 2 | 0 | 4.00 | **4** |
| IOCP, canceled | 3 | 2 | 1 | 6.98 | 13 |
| IOCP, **stays** | 2 | 2 | 0 | 6.00 | **10** |
| IOCP, `http` itself, before | 3 | 2 | 1 | 6.98 | 13 |
| IOCP, `http` itself, **after** | 2 | 2 | 0 | 5.99 | **10** |
| RIO, `http` itself, before and after | 2 | 2 | **0** | 2.00 | 10, with 2 commits and 2 notifies |

- **Linux: one call of five**, for one connection at a time. Row 2 (the cancel and the
  answer in one turn) would have saved the same one; row 3 takes two of six operations
  besides. With 16 connections all make 1.12 calls for a request already.
- **IOCP: three calls of thirteen.** That is the gain.
- **RIO: none.** A canceled read of `rio::tcp_stream` ends for its caller alone: the
  receive stays with Windows, and the next read finds it.
- **An image: none**, since the native stack makes no system call. There and on RIO it is
  the work of ending a read and beginning one.
- No time is promised: what a call costs beside its work was not measured.
- **What it costs in size** (with the two repairs of the connection's end):
  `hello_web.efi`, which has the server twice, over TCP and TLS, 6,592 bytes of code on
  x86-64 and 6,144 on Arm. `web_app_uefi` and `hello_minimal`, whose handlers don't
  wait: 0. A request's instructions, for a handler that is ready at once: between 1 fewer
  and 2 more of some 4,000 (`http_bench`, 24 cases).

## When the read is kept

**One place decides, at the end of `respond_awaited`.** The read stays when all of this
is so; else it is paused before the answer goes, as today:

- it is still under way, and the client hasn't left;
- the handler didn't throw, and no answer before this one was cut or held back;
- the request's buffer wasn't detached;
- no body is left to pull;
- the connection goes on: the client asked for it, this isn't its last request, and the
  server isn't stopping.

An answer that then turns out to be none (no memory for it: a 503) ends the read before
the error is written, which may need that buffer (`send_error`). A connection that closes
behind an answer ends it in `finish()`: after the answer's flush, and before the buffer's
owner goes. **A streamed request always pauses**, rooms and mixed handlers among them:
they are few and long, and a cancel each is nothing.

So a `GET` whose handler waits has the gain. A server that only streams, or that has a
buffered handler, has no such object and gets no byte. A handler that is ready at once (a
plain route) begins no watch today and keeps its path.

The watch moves from the frame of `respond_awaited` to the connection, where a mixed
server has one already. Of what it points to, two things lie in frames that end with the
handler: the stop that it asks for when the client leaves, and the body's reader. **Both
pointers are cleared at the handler's end, before anything is awaited.**

## Who owns the buffer

The read writes into the spare room of `in`, whose front is the request. The rule for a
stream says that who destroys a waiting awaiter abandons the operation, and that the
system may write until it has ended. If the read only borrowed that room, `in` would be
back in its pool when a connection's task is destroyed in that moment (a scope that goes):
**the kernel could write into a buffer that another connection has.**

**Settled by ownership** (`http`'s `detail/lent_room.hpp`). The read's lease has an owner
in a small block of its own, from the allocator of the connection's frames. When the
connection goes while the read is under way, `in` goes to the owner, and both go back when
the system gives the lease back. The block is taken at the first read beside a handler and
serves all later ones: one of 56 bytes for each connection whose handler waits (or pulls a
body), none for one that only has handlers that are ready at once. A refusal is a refused
frame's. (At the end of the block for the requests' frames it would have cost no
allocation, but that block is elided under Clang.)

- A throw that would leave `run()` with the read under way (a refused frame) is kept, the
  read is ended, which takes no frame, and then it goes on. An exchange stream panics when
  a read of it is given up.
- Where nobody looks into the buffer meanwhile, the read takes the whole lease, as the
  idle read does: a buffered body, and the linger.
- `tls-stream` lends its own `in` to the transport too, with an owner beside it
  (`input_owner`) in all three places that hold a connection in memory of their own. What
  it *sends* is not owned so: who destroys the state before `quiesce()` has ended gets a
  panic.
- **Test:** a stream that keeps the lease after its awaiter was destroyed, as io_uring
  does, under each way to read; the pool's one buffer isn't there until it gives it back.

**What lies in front of the next request is dropped by who takes the read's result.**
With a read under way nobody slides what is in `in`. The request leaves one number, the
bytes to drop, and they go when the read has ended. It is 0 when the handler detached the
buffer, and "the client is quiet" means: nothing behind them. Both are asserted.

The price: the next request's first bytes, some hundred, are copied to the front, where
today they arrive there. When a request fills the buffer to its end, no watch begins, as
today. When it leaves one byte, the next request takes two reads.

## Its ends

"New" is what has no counterpart today.

| What happens | While the handler runs | While the answer goes out | Once it has gone |
|---|---|---|---|
| Nothing comes | the read waits | the same | it is the next request's. The idle time begins **now**, as a deadline that cancels the read |
| A whole request (pipelined) | it lies behind this one and the read has ended; who leaves after that isn't noticed, as today | **new:** the same. What the answer's level said was decided before it came, and stays | slid to the front, parsed |
| A part of a head | the same | **new:** the same | slid to the front; the head's time begins, as for bytes that came before |
| The client resets | the handler's stop is asked for; no answer's `keep` | **new:** the connection ends after the send, which fails by itself | the connection ends |
| The client closes its side | the handler's stop is asked for, and what it answers is sent | **new:** noted. The answer goes whole | the end is taken, without another read; the close is in good order |
| The server stops | the handler's stop; the read is paused at its end | **new:** the answer goes whole, then the read is ended | the connection ends at once, as an idle one does today |
| `cut` | nothing of the read's | the send ends, then the read is ended | as today: nothing. `cut` alone wakes no connection that waits for a request |
| The send fails | | the read is ended in `finish()`, or by `cut` and `write_timeout` the same | |
| A frame is refused | the read is ended, then the refusal goes on | the same | the same |
| The task is destroyed | the owner keeps the buffer | the same | the same |

**A time limit.** The watch has none, rightly. Each way to wait for the read once the
answer has gone sets one. **Two readers:** `read_in` takes the read's result when there
is one and begins one of its own only else, and the body's reader ends it first.

**The server stops, over TLS.** A TLS read that has to answer a KeyUpdate and finds no
room behind a large answer waits for that answer to go. `http` cancels such a read at the
end of a handler, at the stop and at the idle limit, and the answer must arrive whole. So
it reads the transport while it waits, and the cancellation ends that read and not the
write (`tls_stream_test`, "a canceled read that waited for room in `out` leaves the output
whole"). The open item above is where it can't.

**`web-server`** has a wrapper that would be wrong with a kept read. Its `awaited_read`
asks when a read *begins* whether a request is under way: if none is, the server's end
cancels the read; else it does nothing. A read that began under a handler wouldn't hear
the end, and each quiet connection would hold the server until its idle time is over. So
it asks at the end itself. That the connection closes, it hears from http now, by the
stream's optional `no_more_requests()`, also where a reset waits. The watch's read already
asks at the end whether a request is under way (`asked`). And a request that is answered
after the end has to end the read then. That must leave `cut_idle` alone: it says that no
request was under way, and with it the linger's read would be canceled too, whose work is
that no reset overtakes the last answer. **Tests,** in `web_server_end_test`: the end
while a kept read waits; the end during a handler whose client sends more just behind the
answer, which arrives whole, then an end and no reset.

**Pipelining.** A canceled read can still hand over bytes that have come, and then a
complete next request lets this answer be held for one send with its own. A kept read
isn't asked, so that answer goes alone: one send more, and no harm.

## The close waits for the stream

**What was lost.** An answer that `http` has handed over whole may still lie in TLS
(`plain` and `out`, some 20 KB), because TCP takes nothing. A client that has ended its
side leaves the server nothing to read, so the linger ended at once and the close came.
TCP's close goes on sending, for a time of its own; TLS's drops what it holds.

**Who repairs it: who has the clock.** TLS's `close()` can't: it may not suspend, and a
pump that went on after it would hold `quiesce()`, and so the connection's memory, for as
long as the client likes, since TLS has no time limit anywhere. So `http` and `http2` end
their output with an empty write of `io::flush | io::end`, which TLS completes when TCP
has all. `http` did that after the server's stop already; now it does so at every close
behind an answer that wasn't flushed. What a program on plain `tls-stream` can rest on is
written in its README: an awaited write with `io::flush` or `io::end` leaves nothing
behind; `shutdown_write()` or `io::more` and then `close()` promises nothing (decision
0293).

| The wait, in `finish()` | For whom | How long at most |
|---|---|---|
| A client that reads slowly | TCP's room | `write_timeout` from the close, for all of it |
| One that never reads, its side ended or idle | the same | `write_timeout` (after `idle_timeout`, if idle); the linger finds the end there and closes |
| The server's stop comes meanwhile | the same | unchanged: a send under way keeps its time |
| The stop came before | the same | the one end of all sends after the stop |
| `cut` | nobody | ends the wait at once |
| The client resets, or the stream is broken | nobody | the write fails at once |
| A send failed before, or ran out of its time | nobody | no wait: nothing is written behind it |
| A busy connection | | never comes here |

**On Linux too** (`web::serve` with `web::https`, a client with a receive buffer of 4 KiB
that asks, ends its side and reads 150 ms later). The kernel takes 1,792,022 bytes there
and keeps them through the close, so only an answer that ends just behind that is hit: of
300 sizes from 1,780,000 to 1,839,800 nine came short before the repair, none after it.

**What it costs.** A request over a kept https connection, both ends: 324,038 instructions
for 324,034. `hello_web`: 144 bytes of .text more on kvm-x86_64, none on qemu-aarch64. A
connection's end makes one write of no bytes where it made a shutdown.

**Not hit:** HTTP/3, where each request ends its stream's side and the connection isn't
closed by that.

## Tens of thousands of quiet connections

**Today every connection holds its read buffer for its whole life**, quiet or not, in both
versions. With `web-server`'s 16,384 bytes, 10,000 quiet connections hold 164 MB. The kept
read leaves that as it is.

### What a quiet connection holds, counted

2027-01-01, `web::serve` with one route, Clang 20 (`linux-clang`), each connection asked
once. Bytes for one connection. The blocks were counted in the allocators by size and
caller, with 2,000 connections over http and with HTTP/2 and 400 over https; resident
memory without that count, with 2,000, 1,000 and 1,000.

| Owner | http | https | https, HTTP/2 |
|---|---|---|---|
| HTTP/2's connection: 100 places for streams, 16 KiB each for a field block and for its decoded text | | | **81,184** |
| TLS's block | | **57,792** | **57,792** |
| The read buffer (`in`) | 16,384 | 16,384 | 16,384 |
| The task of the accept, with `http`'s connection and its frames inside | 6,752 | 8,248 | 8,272 |
| The task that ends TLS (`quiesce`), a frame of a read, HTTP/2's table | | 648 | 1,000 |
| A slab's record, the scope's task | 184 | 184 | 184 |
| **Together** | **23,320** | **83,256** | **164,816** |
| Resident on Linux, where only touched pages count | 11.7 KiB | 36.4 KiB | 108.7 KiB |
| 10,000 of them, resident | 114 MiB | 355 MiB | 1,061 MiB |

The ring has nothing for each: the operation lies in a frame. What Linux keeps for a
socket isn't in this.

**In an image all of it is memory, and the page heap rounds up to a power of two of
pages.** Over http counted on two `net::machine`s joined by a cable, 100 connections; the
other two columns are worked out from the sizes above, not run.

| KiB for one connection | http | https | https, HTTP/2 |
|---|---|---|---|
| HTTP/2's connection | | | **128** |
| TLS's block | | **64** | **64** |
| TCP's two rings | 32 | 32 | 32 |
| The read buffer | 16 | 16 | 16 |
| The task | 8 | 10 | 10 |
| TCP's place, and the rest (by subtraction) | 2 | 2 | 2 |
| **Together** | **58** | **124** | **252** |
| 10,000 of them | 0.6 GiB | 1.2 GiB | 2.4 GiB |

**What follows from it.** HTTP/2 holds most wherever it is spoken, then TLS, then TCP's
rings (not in this batch), then the buffer that the first design was about. The buffer
comes first all the same: its time limit is what tells TLS that the connection is quiet.

### What came back

2027-01-01, `web::serve` with one route, Linux, Clang 20, 2,000 connections that came at
once. KiB for each: resident, as the process had it; taken and held, as the page heap
counts.

| | http: resident | taken | held | https: resident | taken | held |
|---|---|---|---|---|---|---|
| Before this, always | 11.7 | | | 31.5 | | |
| After the burst | 11.7 | 28.7 | 23.6 | 35.5 | 127.0 | 99.3 |
| **After the pause** | **8.2** | 29.7 | 7.9 | **20.5** | 128.0 | 19.7 |
| One in ten awake | 8.5 | 29.7 | 9.5 | 22.1 | 128.0 | 27.7 |
| All asked again | 12.0 | | | 36.0 | | |
| After the second pause | 8.2 | | | 20.5 | | |

**Without a change of the page heap https was worse than before, 79.8 KiB after the
pause:** what a connection keeps holds its chunk of 2 MiB, and the free runs beside it
kept their memory. So the heap cools free runs when hosted (decision 0113, its last
amendment). A busy connection over https holds 72 KiB where it was 64.

**A load that swings,** 2,000 over https busy for a second and quiet for two: some 590
calls a second, 3,500 to 3,760 page faults a second for 1,770 to 1,960 without cooling,
and 22.4 KiB resident in the pause for 31.6 to 32.2. By the counted prices (2.4 us a call,
1.5 a fault) that is 0.4 % of a processor, and 1.1 % by their prices beside seven busy
threads. The time of the processor didn't show it: three pairs by turns gave 117, 154 and
133 ms a second with, 153, 135 and 152 without. An answer after a pause pays some 7.5 us
of faults, and a connection whose end cools 32 runs, the most, some 77 us.

**What a busy server pays,** in instructions, both ends together: a request over a kept
http connection 8,089 for 8,041, over https 324,130 for 324,006, over a new connection
14,109 for 13,982. A run of 16 KiB or more taken from the page heap and freed, 154 for
129, and one page 138 for 129; where that empties a chunk, 169 for 688.

In an image nothing is cooled, and what goes back is free for others alone (1,000
connections; taken and held): http 67.6 and 42.7, where 58.4 were held; https 149.5 and
53.8, where 125.5 were.

### The design

**Proposed, text alone (2027-01-01).** A connection that was quiet for some time ends its
read **once**, gives the buffer back, and waits for the next request without it. A busy
connection never gets there, so no request pays for it.

**What it waits with.** Two ways:

| | A. No buffer at all | B. A small one, 256 bytes |
|---|---|---|
| Asked of a stream | a new optional call: "tell me when a read would return at once" | nothing: a read, as today |
| io_uring | a poll operation for `tcp_stream`, to be written | as it is |
| IOCP | a receive of 0 bytes, to be written; `tcp_stream` refuses an empty lease today | as it is |
| RIO | can't: Windows refuses 0 bytes. The stream's slot would have to wait | as it is |
| Native stack, TLS | each needs the call too, TLS with its own answer when it holds plaintext | as they are |
| Held by 10,000 connections | nothing | 2.6 MB, for 164 MB today |
| The first request after the pause | a wake, then its read | its read; a second one when it is longer than 256 bytes, which a browser's is |
| Can go wrong | a wake with nothing behind it; each stream's own case | a request in two pieces, which the head's loop has always had |

**B, for that reason:** it takes one place in `http` and no stream. What A saves beyond it
is under 2 % of the whole.

**Who owns the small one.** The system may write into it after the connection has gone, as
into the big one. So it lies in the block that owns the buffer already (`lent_room`'s
`owner`), which outlives the read: from 56 bytes to 312. That makes `lent_room` the one
place that knows all three things: whether a read has the room, whether the buffer may go,
and where the next read writes. It refuses to give the buffer back while it is lent.

**The steps,** in `one_request`, where it waits for a first byte:

1. The read waits under the idle time, kept or new. At "quiet" it is ended as at the idle
   time. Bytes that came meanwhile are taken first, and then the connection wasn't quiet.
2. With nothing in it, `in` goes back to its pool. The watch's frame goes too: up to 448
   bytes that a quiet connection keeps since its read does.
3. A read into the small room, under what is left of the idle time.
4. Its bytes came: a buffer is taken, they are copied to its front, and all goes on as
   when a part of a head has come. The head's time begins at the first of them.

**Its ends.** Each is a case before it is code.

| What happens | While the big read is ended | While the small one waits | Before there is a buffer again |
|---|---|---|---|
| A request, or a part of one | taken; no quiet | step 4 | |
| The client ends, or resets | the connection ends | the same | |
| The server stops | the same, at once | the same: the small read has the same token | the request is answered, as one that came just before the stop |
| The idle time ends | it is later than "quiet", always | the connection ends, without a 408 | the head's time has begun |
| The connection is destroyed | `lent_room` keeps the buffer | `lent_room` keeps the small room | nothing is under way |

Out of memory has no row: the program panics (decision 0295), and a pool with no buffer is
that too. So a handler with `quiet_after()` needs a pool that grows, or a fixed one with a
buffer for each connection that `max_connections` lets in.

**What `http`'s step alone does not give back:** TLS's block (the next heading), HTTP/2's
connection (the one after it), and the native stack's rings (`phase-16-copies.md`, step
A).

### TLS between two records

The block is taken apart in two. **What stays, some 5 KiB:** the connection (keys,
sequence numbers, secrets, the transport; 3,995 bytes today), and small rooms: 256 bytes
to read into, 256 to send from, 64 of text to seal. **What goes, 53,770 bytes:** `in` and
`out` (16,645 each), `plain` (4,096), and the room for a handshake message in several
records (16,384). Nothing that a busy connection does changes: it has both parts. Pages
come in powers of two, so that is 8 KiB and 64, and the small `in` has 2 KiB, since there
is room: most requests after a pause then come in one read.

**Who says that it is quiet.** `http` does, by a new optional call of a stream after its
own read has ended: "nobody reads now; give back what you can". TLS has no clock of its
own, so there is one time limit and not two. The call never waits and never fails; where
something below is in the way, nothing is given back, and it isn't asked again until the
next pause. Every wrapper in between passes it on (the legacy form, `web-server`'s watched
stream, TLS's handle), and one that lacks it is refused when it is compiled.

**The stream is asked before its read is ended.** A read of TLS can have nothing to read
and wait for room in `out`, behind an answer that a slow client is still taking; to end
that read ends the pump's write, and so cuts the answer. That was so at the idle time
only, after 30 s, and would be so after one. So `can_rest()` is asked at the quiet time's
end, and where it says no, the read is left alone until the idle time.

| In the block between two records | Where | At the call |
|---|---|---|
| Keys, IVs, sequence numbers, the secrets for a KeyUpdate and for resumption | the connection | stay |
| Tickets to send | sealed into `out` at the handshake's end; `web::https` sends none | as output, below |
| Output that TCP hasn't taken, sealed or not, an alert, a `close_notify` | `out`, `plain`; the pump runs | in the way: nothing goes |
| Bytes written with `io::more` that wait for others | `plain`, and no pump runs | in the way |
| A half record | `in` | in the way. It is no quiet connection; the idle time ends it |
| Text that was opened and not read | `in` | in the way; `http`'s next read has it at once |
| A half handshake message of the client, after the handshake | the message room | in the way |
| A KeyUpdate from the client | answered when it is read: then it is output | as output |
| A KeyUpdate that we owe and had no room for | there is none: a record isn't read before `out` has room for its answer | |
| A transport read that is under way, or was given up and still writes | `in` | in the way. `http` has ended and awaited its read first, so this is only the one that waits for room in `out` |
| The client's end, an error | flags in the connection | nothing is given back: the connection ends next |

**When the client sends again.** The small read has up to 256 bytes of a record. The large
part is taken, they are copied to its front, and all goes on. A KeyUpdate alone wakes it
too, and the large part then stays until the next pause or the idle time: nobody can make
the server take it more often than once for each of their records.

With no memory for the large part the program panics (decision 0295).

**When the connection is destroyed while it is quiet,** the small read may still write
into its room. So the owner of reads that are given up (`input_owner`) lies in the part
that stays, and that part goes back when the read has ended. Both parts are wiped.

**Secrets.** The large part held opened text, text to seal and the client's handshake
messages. It is wiped before it goes back, at each pause and at the connection's end, and
the part that stays at the end. Tests read the pages after they went back.

**Which read is under way, and into what.** At most one of the transport's, always, and
none is given up (an exchange stream panics then):

| Moment | The transport's read | Writes into |
|---|---|---|
| A busy connection waits for a request | one | `in`, the large one |
| `http`'s time is up | that one is canceled and **awaited** | `in` |
| The call | none; asserted | |
| Quiet | one, of `http`'s next read | the small `in` |
| Bytes came | none: it has ended | |
| The large part is taken, the small `in` copied to its front | none | |
| The rest of the record | one | the large `in`, behind the front |

So the exchange happens in one place, where a transport read has ended with bytes and
before the next begins, and nothing is awaited in it.

**What must fit in the small `out` at once.** Its lower limit is there already
(`stream_state::min_out`, 236 bytes): a record that is written whole or not at all needs
24 bytes (an alert, a `close_notify`) or 27 (the answer to a KeyUpdate), and 128 bytes are
always kept free for one. Text needn't fit: what a program writes while the small rooms
are there goes in small pieces, each a record of its own. `http` writes nothing then but
the 408 of a server that closes after the idle time without one, so that is rare.

### HTTP/2's connection: a batch of its own, right after

Decided by the lead (2027-01-01), since nothing there is lent to a system and it needs no
clock. The count puts it first: 81,184 bytes, of which 44 KB are the protocol's storage
and some 36 KB the places of 100 streams. Two ideas:

- **One decoding room for each core.** The decoded text (16 KiB) and its fields are needed
  from a field block's end until the request is stored. That is right only if nothing is
  awaited while it is in use, which is to be shown. **The block itself (16 KiB) is another
  thing:** a head in several CONTINUATION frames is gathered there over several reads, so
  it can't be shared; but it is needed only then, and may be taken for it and given back.
- **The places of streams** are no places any more: each open stream takes a record of its
  own from the pool at its HEADERS and gives it back at its end, and there is no number of
  them in a type (the owner's direction of 2027-01-01: decision 0048, its last amendment).

What each of 1,000 quiet connections of a program by hand holds (linux-clang, resident /
taken from the system / held by the pools, KiB), before and after:

| | HTTP/1.1, quiet | HTTP/2 before | HTTP/2 after |
|---|---|---|---|
| http | 9.4 / 26.6 / 9.0 | 90.5 / 208.9 / 152.8 | 14.2 / 38.9 / 28.9 |
| http, once 60 requests at a time | | 102.5 / 206.8 / 152.8 | 26.2 / 41.0 / 28.9 |
| https | 21.1 / 127.0 / 19.8 | 111.8 / 251.9 / 227.3 | 35.1 / 133.1 / 102.9 |
| https, once 60 requests at a time | | 131.8 / 251.9 / 227.3 | 55.1 / 133.1 / 102.9 |

`web_server_h2_rest_test` holds the difference to an HTTP/1.1 connection that keeps its
buffer: 4,719 bytes for each of 1,000 in the clear and 4,456 over TLS, where both were
131 KB (linux-clang).

Its `in` needs the clock, and that loop's own repair (below).

**The price, to be measured at its first build:** one read and one cancel for each pause;
the code in every server; the instructions of a request (a count that must not change,
since "quiet" is only another time for a deadline that is armed today). And what comes
back: the pages held by 10,000 connections, before and after, since a slab goes back
whole.

**Order of work:** a counted test that holds 1,000 quiet connections and reads the pool's
slabs; `lent_room` with the small room, its table as a random test; `one_request`; then
TLS. Both go to main together.

## HTTP/2, not with this

Decided by the lead (2027-01-01). There the loop awaits the read and nothing else, so each
handler's end cancels it to be heard. A kept read asks for another kind of wait, one that
either the read or a handler ends, and that holds all limits. It saves about one cancel
and one receive for each wake, less when several streams share one. Before anybody builds
it, three things need an answer and one a count:

- **The head's time limit.** It is given back when a head is whole, not when bytes came:
  else a client that sends an octet before each limit keeps its connection for ever. And
  whether a head has begun is read from `in_`, which is empty while a read has it. So it
  is decided before the lease is lent, and kept with the read. (Today's code is right:
  `web_server_h2_bounds_test` has an octet a second beside a handler that runs, and half a
  head beside a stream that sends all the while.)
- **A read that ends as it begins wakes nobody** (TLS with plaintext left over, first
  bytes that were read before). With a handler running there is no limit either. So: begin
  the read, look at it and at who was woken, then wait, with nothing between the last look
  and the wait.
- **Every exit ends and awaits the read, in one place behind the loop, before
  `finish()`:** a failed send, the cut, the final GOAWAY with no stream open (the ordinary
  end of a stop), the client's GOAWAY, no output buffer, a frame refused inside
  `finish()`. Else the linger is left out and a reset takes the last answer, and over TLS
  the block goes while the transport writes into it. At a time limit the ended read's
  result is taken first.
- **The count:** whether the canceled sleep costs a pass of the loop more than the
  canceled read does.

## To show that it is so

- Over a counted stream, for each request of a handler that waits: 1 read and 0 cancels,
  and one cancel at most in a connection's life. On io_uring and IOCP the table's numbers.
- A `POST` whose body came with its head and is itself a valid request, of which the
  handler reads one piece and then waits and answers; then a second request. Exactly two
  requests are served. Over pulling and mixed handlers.
- A handler that is a plain function, detaches and returns a task that waits; then a
  second request.
- A quiet client after a kept read: closed after the idle time, without a 408. `cut`
  alone leaves it its idle time.
- A case for each cell that says "new", and a reset at each turn of a slow answer, on
  linux-asan.
- `each_refused` over awaited, pulling and mixed handlers.
- The random pipelines of `http_held_test` with a client that leaves, half-closes or sends
  on at any time in each phase.
- At the first build: `hello_web_memory`, the frames, `insn.py http_bench`, and the
  footprint of a server without an awaited handler.

## What is not known

- How long "quiet" is. A second is a guess. Shorter than a person's pause between two
  clicks it costs each click a cancel and a second read; much longer, and a crowd that
  comes once holds its buffers all that time.
- Whether a server that has only handlers that are ready at once should have it. It takes
  no owner's block today, and would take one at its first pause.
- Whether an image with a fixed table of 48 connections should: it gains 0.8 MB at most.
- TLS was not counted. A canceled read there has the work of both layers.
