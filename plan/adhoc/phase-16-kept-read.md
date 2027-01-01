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
        the output as before.
- [x] The stream contract has a read that waits through many writes, on every stream
      (`read_through_writes`, in both suites): the simulated streams, native TCP,
      `uring::tcp_stream` and `tcp_exchange_stream`, IOCP, RIO, TLS and the two UARTs. None
      of them had a fault there.
- [x] TLS's own `in` has an owner too: the pages of a connection of `tls::connect` and of
      `web::https`, and the slot of `web-host`'s server, go back when the system's last
      read has ended, and are wiped (`tls_stream_abandoned_test`, and a case each in
      `tls_connect_memory_test` and `web_server_last_word_test`).
  - [ ] `web-host`'s slot has no test of it: a handler there has to give up a read of a
        body over TLS and its connection to end. Nor is that slot wiped, then or today.
- [ ] A connection that is destroyed while it *writes* can leave the system with memory
      that is somebody else's: what a handler gave to `write_borrowed` or `write_gather`,
      and the slices of a handler with rooms on a stream without `write_gather`
      (`by_range`), which go back to the pool at once. Owned sends are safe. Judged
      (2027-01-01): the slices are ours, so they get an owner as the read's buffer has one,
      or go as the lease itself; small, and only a program that destroys a connection's
      task in the middle of an answer needs it, which none in the tree does. A handler's
      own memory can't be kept by us: it stays a sentence in the README, which has both
      until then.
- [ ] The read is kept over HTTP/1.1, where nothing is in the way.
- [ ] Right after it: a quiet connection gives its read buffer back ("Tens of thousands of
      quiet connections").
- [ ] HTTP/2, only once its three conditions have an answer ("HTTP/2, not with this").

## What it saves, counted

One request with one question to a second connection, whose answer takes 100 us, over
loopback on 2027-01-01. 5,000 requests each, one client, a program by hand (not in the
tree): once with the watch canceled, once with the one read that stays. `http` itself was
counted the same way on Windows, and makes the same calls as the program does there.

| For each request | receives | sends | cancels | `io_uring_enter`, or asks of the port | all calls |
|---|---|---|---|---|---|
| io_uring, canceled | 3 | 2 | 1 | 5.00 | 5 |
| io_uring, **stays** | 2 | 2 | 0 | 4.00 | **4** |
| IOCP, `http` itself | 3 | 2 | 1 | 6.98 | 13 |
| IOCP, canceled | 3 | 2 | 1 | 6.98 | 13 |
| IOCP, **stays** | 2 | 2 | 0 | 6.00 | **10** |
| RIO, `http` itself | 2 | 2 | **0** | 2.00 | 10, with 2 commits and 2 notifies |

- **Linux: one call of five**, for one connection at a time. Row 2 (the cancel and the
  answer in one turn) would have saved the same one; row 3 takes two of six operations
  besides. With 16 connections all make 1.12 calls for a request already.
- **IOCP: three calls of thirteen.** That is the gain.
- **RIO: none.** A canceled read of `rio::tcp_stream` ends for its caller alone: the
  receive stays with Windows, and the next read finds it.
- **An image: none**, since the native stack makes no system call. There and on RIO it is
  the work of ending a read and beginning one.
- No time is promised: what a call costs beside its work was not measured.

## When the read is kept

**One place decides, at the end of `respond_awaited`.** The read stays when all of this
is so; else it is paused before the answer goes, as today:

- it is still under way, and the client hasn't left;
- the handler didn't throw, and no answer before this one was cut or held back;
- the request's buffer wasn't detached;
- no body is left to pull;
- the connection goes on: the client asked for it, this isn't its last request, and the
  server isn't stopping.

An answer that then turns out to be none (no memory for it: a 503) or to close the
connection pauses the read after all. **A streamed request always pauses**, rooms and
mixed handlers among them: they are few and long, and a cancel each is nothing.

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

- A throw that leaves `run()` with the read under way (a refused frame) needs nothing
  more: it is the same case.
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
| The send fails | | the read is ended, in the one place behind `run()`'s loop | |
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

## Tens of thousands of quiet connections

**Today every connection holds its read buffer for its whole life**, quiet or not, in both
versions. With `web-server`'s 16,384 bytes, 10,000 quiet connections hold 164 MB. The kept
read leaves that as it is.

The repair is the next step after it. A connection that was quiet for some time (a second,
say) cancels its read **once**, gives the buffer back, and waits for bytes without one. A
busy connection never gets there, so that cancel costs a request nothing. Who can wait so:

| Stream | Waits without a buffer |
|---|---|
| io_uring | `tcp_exchange_stream` does: the kernel takes a buffer when bytes come. `tcp_stream` would need a poll operation |
| IOCP | a receive of 0 bytes; not written |
| RIO | Windows refuses 0 bytes. The stream's slot waits, and the connection's own buffer could come after it |
| Native stack | the bytes wait in TCP, and the read has only to be told |
| TLS | as the stream below it |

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

- How long "quiet" is, and what 10,000 connections gain by the step after this one.
- TLS was not counted. A canceled read there has the work of both layers.
