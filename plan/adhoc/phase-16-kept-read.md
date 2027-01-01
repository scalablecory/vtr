# The watch that becomes the next request's read

Row 3 of [what a request asks io_uring for](phase-16-enters.md), decided by the lead
(2026-12-31): yes in principle, in place of its row 2 and on every system. This is the
design, before any code; a reader reads it first. "The read" is the one that waits while a
handler runs and that nobody cancels any more.

- [ ] Built for HTTP/1.1 (awaited, then pulling and mixed handlers) and for HTTP/2.
- [ ] A step of its own, later: a quiet connection gives its read buffer back ("The
      buffer").

## What it saves, counted

`me` on 2027-01-01 with the loop of row 1, `suite_trace.py vtr --count-operations`, at a
load of 17 to 23 (trials, no results of the server). The load's requests and the ring's
counts don't begin and end together. So each cell has the count for a request, and behind
it that for one cancel, which each request makes once.

| io_uring | calls | operations | receive | send | cancel |
|---|---|---|---|---|---|
| HTTP/1.1, 1 connection | 7.49, 5.27 | 8.92, 6.28 | 4.46, 3.14 | 3.03, 2.13 | 1.42, 1 |
| h2c, 1 connection | 5.06, 5.60 | 5.97, 6.60 | 2.98, 3.30 | 2.08, 2.30 | 0.90, 1 |
| HTTP/1.1, 16 connections | 1.12, 1.12 | 5.10, 5.11 | 2.46, 2.46 | 1.63, 1.63 | 1.00, 1 |

Then the same exchange by hand, with no `http` in it: one read of a client, a question to
a second connection whose answer takes 100 us, the answer. Once with the watch canceled,
and once with the one read that stays. 5,000 requests each, one client; the programs are
not in the tree. `http` itself was counted the same way on Windows, and the loop by hand
makes the same calls as it there.

| For each request | receives | sends | cancels | `io_uring_enter`, or asks of the port | all calls |
|---|---|---|---|---|---|
| io_uring, canceled | 3 | 2 | 1 | 5.00 | 5 |
| io_uring, **stays** | 2 | 2 | 0 | 4.00 | **4** |
| IOCP, `http` itself | 3 | 2 | 1 | 6.98 | 13 |
| IOCP, canceled | 3 | 2 | 1 | 6.98 | 13 |
| IOCP, **stays** | 2 | 2 | 0 | 6.00 | **10** |
| RIO, `http` itself | 2 | 2 | **0** | 2.00 | 10, with 2 commits and 2 notifies |

- **RIO has it already, one layer below.** A canceled read of `rio::tcp_stream` ends for
  its caller alone: the receive stays with Windows, and the next read finds it. So row 3
  saves no call there, only the work of ending a read and beginning one.
- The native stack makes no system call, so there too it is that work alone.
- No time is promised: what a call costs beside its work was not measured.

## Whose read it is

One object for each connection, `kept_read` for now. It has the lease that is lent, a
cancel source, the result, and a place for the one who waits. Its coroutine is what
`watch_peer` is today. Its states: **none**, **under way**, and **ended** with bytes, the
end, a failure or canceled. A result is taken once. Today this stands in the frame of
`respond_awaited` and goes with each request; it moves to the connection.

- **Only who watches today has one:** awaited, pulling and mixed handlers. A server that
  only streams, or that has a buffered handler, gets no byte. A handler that is ready at
  once (a plain route) begins no watch: it has one receive and no cancel today, and keeps
  its path.
- **Memory of a quiet connection**, by today's frames (linux-gcc, linux-clang): the
  watch's 368 and 248 bytes stay, where now `read_head`'s 344 and 216 wait. So some 30
  bytes more, and the object, which a mixed server has in its connection already.

## The buffer, and tens of thousands of quiet connections

**Today every connection holds its read buffer for its whole life**, quiet or not, in both
versions: `run()` takes `in` once, and HTTP/2's `in_` goes with each read. (The page of
row 3 said that an idle one gives it back. It doesn't.) With `web-server`'s 16,384 bytes,
10,000 quiet connections hold 164 MB. Row 3 makes that neither better nor worse: the same
buffer waits in the same place. So it is for every connection, and not for a busy one
alone.

It doesn't stand in the way of the repair either, which is a step of its own. A connection
that was quiet for some time (a second, say) cancels its read **once**, gives the buffer
back, and waits for bytes without one. A busy connection never gets there, so that cancel
costs a request nothing. Who can wait so:

| Stream | Waits without a buffer |
|---|---|
| io_uring | `tcp_exchange_stream` does: the kernel takes a buffer when bytes come. `tcp_stream` would need a poll operation |
| IOCP | a receive of 0 bytes; not written |
| RIO | Windows refuses 0 bytes. The stream's slot waits, and the connection's own buffer could come after it |
| Native stack | the bytes wait in TCP, and the read has only to be told |
| TLS | as the stream below it |

**Nothing slides while a read is under way, and no read is canceled for it.** The read
writes behind the request in `in`, whose head and body are views into the front. Two
moments slide what is behind them to the front, and in both the kernel has no address:

- the answer has gone, and the read had ended before (a pipelined request): `drop_request`
  does it, as today;
- the read ends after the answer has gone: then, before the bytes are parsed.

So the requests don't walk through the buffer, and the least size of the spare room that
row 3 feared isn't needed: a read begins behind one request at most. The price is a copy
of the next request's first bytes, some hundred, which arrive at the front today. When a
request fills the buffer to its end, no watch begins, as today. When it leaves one byte,
the next request takes two reads.

**Others who want `in`:**

| Who | Today | With the read |
|---|---|---|
| `request::detach()`, and an answer forwarded from it | refused while the watch reads | the same |
| `send_error(.., &in)`: the error goes in the request's buffer | the watch has ended | the read is ended first (canceled and awaited); the connection closes anyway |
| `finish()`, which lingers with `in` | no read | the same |
| A body's reader, which slides and reads | ends the watch before, begins it after | the same. A request whose body isn't here whole has its cancels as today; only a watch that begins when the body is whole stays |

## Its ends over HTTP/1.1

"New" is what has no counterpart today.

| What happens | While the handler runs | While the answer goes out | Once it has gone |
|---|---|---|---|
| Nothing comes | the read waits | the same: every stream takes a read beside a write (`full_duplex` of the stream contract) | it is the next request's. The idle time begins **now**, as a deadline that cancels the read |
| A whole request (pipelined) | it lies behind this one and the read has ended; who leaves after that isn't noticed, as today | **new:** the same. What the answer's level said was decided before it came, and stays | slid to the front, parsed |
| A part of a head | the same | **new:** the same; its head's time begins once the answer has gone, as for bytes that came before | slid to the front; the head's time begins; further reads are today's |
| The client resets | the handler's stop is asked for; no answer's `keep` | **new:** the connection ends after the send, which fails by itself. The send isn't canceled for it | the connection ends |
| The client closes its side | the handler's stop is asked for, and what it answers is sent | **new:** noted. The answer goes whole | the end is taken from the object, without another read; the close is in good order |
| The server stops | the handler's stop | the answer says `close` if its head hasn't gone. The read is ended after it | the deadline's source is linked to the stop: the connection ends at once, as an idle one does today |
| `cut` | nothing of the read's | the send ends, then the read is ended | the connection ends |
| The handler ends its own work (a deadline of its own, a question it cancels) | nothing: it can't reach the read | | |
| The handler throws, or a 503 | the read stays | as an answer. If the connection closes, the read is ended before `finish()` | |
| The answer says `close`, or is the last one allowed | | the read is ended after it: one cancel for a connection, not for each request | |

**The four faults that this can bring, and what refuses each:**

1. **The stop source that the read asks lies in the handler's frame.** When the handler
   has ended, the object's pointer to it is cleared before anything is awaited. Else a
   client that leaves during the answer writes into a freed frame. Test: a reset at each
   turn of a slow answer, on linux-asan.
2. **A throw while the read is under way leaves the kernel an address into `in`.** Today
   nothing is under way when a send's frame is refused, so the throw may leave `run()` at
   once. So `run()` gets one place behind its loop, for a throw too, that ends the read.
   It may not need memory: `pause_watch` is a coroutine, whose own frame can be refused,
   and becomes an awaiter. Test: `each_refused` over an awaited, a pulling and a mixed
   handler.
3. **A read without a time limit.** The watch has none, rightly. Each way to wait for it
   once the answer has gone sets one. Test: a handler that takes longer than the idle
   time, whose connection then ends an idle time after the answer.
4. **Two readers.** `read_head` and the body's reader begin a read only in the state
   "none", which is asserted.

**Rooms.** A mixed handler's watch is ended today when the handler returns, before its
last bytes go. With the body whole it stays. The sends beside it are there today. An
answer that only a reset can cut ends the read before `finish()` waits.

**Pipelining.** An answer is held when the next whole request is in `in` at the handler's
end. That look is taken in one turn, and no read ends within it, so nothing changes.

**`100 Continue`** is sent by who reads a body that isn't here. The read is none or ended
then, as today, and after it that reader goes on.

**Upgrades.** There are none over HTTP/1.1: the server sends no 101. Who adds one has to
end the read, and to give what it brought to the new owner.

**Wrappers of a stream** see a read that lasts from one request into the next, and
**`web-server`'s would be wrong with it.** Its `awaited_read` asks when a read *begins*
whether a request is under way. If none is, the server's end cancels the read; else it
does nothing. A read that began under a handler and then waits for the next request
wouldn't hear the end: each quiet connection would stay until its idle time is over, and
the server with it. So it has to register always and ask at the end itself; and a request
that is answered after the end has to end the read then, where now the next read ends as
it begins. That goes in the commit of HTTP/1.1, with a case for each in
`web_server_end_test`. The other wrappers of a `read` that I looked at pass it on, or give
what they have (`legacy_stream`, `either_family_stream`, `begun_stream`, `first_look`,
`secure_stream`).

## HTTP/2

No request borrows from `in_`: the read owns the lease while it runs. The loop awaits the
read and nothing else, so a handler's end, a post and a body that was read cancel it to be
heard (`wake()`). A wake can't resume the loop itself: it may come from inside a handler.

**The loop waits for a time, not for the read.** While handlers run it awaits the timer's
sleep until its next limit, with a cancel source of its own. The read's end and `wake()`
cancel that sleep, which posts the loop to the executor; no system call is in it. Then the
loop looks at both: has the read ended, is somebody woken?

- While no handler runs and no read is under way, it awaits the read itself, as today. So
  a server of plain routes pays nothing.
- Each wait has its own limit, worked out anew. That answers what row 3 feared, a hang: no
  limit stands in a read that began under other conditions.
- The head's time (`head_left_`) is taken from for as long as the loop waits, and given
  back when bytes came. Today that is at the read's end.

| What happens | Then |
|---|---|
| Bytes and a wake in one pass | one turn of the loop: the result is taken, then the answers are written |
| The client left while a handler ends | the answer is tried and fails, then the end is taken, as today |
| The stop | cancels the wait, not the read: GOAWAY goes, and the same read brings the PING's answer. One cancel less |
| The idle, read or head limit | the loop ends; the read is canceled and awaited before `finish()`, which needs `in_` to linger |
| A refused frame | `s_->close()` ends the read. It is awaited without memory, before the handlers are |
| A body that waits for its handler (`parked_`) | no read is begun, as today |
| A slow write | **new:** the read goes on beside it. Its bytes wait in the object, one buffer at most, so the client is still held back |

The last row changes nothing that a client can see: the loop alone looks at the bytes, so
a WINDOW_UPDATE or a reset still waits for the write's end.

## To show that it is so

- Over a counted stream, for each request of a handler that waits: 1 read and 0 cancels,
  in both versions; and one cancel at most in a connection's life.
- On io_uring and IOCP, the table's numbers: 4 calls with 4 operations, and 10 calls.
- A case for each cell that says "new", and for each of the four faults.
- The random tests (`http_rooms_random_test`, `http_held_test`) with the watch: a client
  that leaves, half-closes or sends on at any time in each phase.
- At the first build: `hello_web_memory`, the frames, `insn.py http_bench` for the copy
  and the loop's turn, and the footprint of a server without an awaited handler: +0.

**The order:** the object with a test of its own over a scripted stream; HTTP/1.1 with
awaited handlers, and `web-server`'s wrapper; pulling and mixed ones; HTTP/2. Each is a
commit that can stand alone.

## What is not known

- Whether the canceled sleep costs HTTP/2 a pass of the loop more than the canceled read
  does. Read in the code: a canceled sleep ends in `executor::post`, without the kernel.
  The count decides.
- Whether `kept_read` belongs in `async-io` or is written in `http` and `http2` each. Two
  users speak for one. But HTTP/1.1 lends a part of its buffer and HTTP/2 gives the whole
  lease.
- How long "quiet" is, and what 10,000 connections gain by the later step.
- TLS was not counted. A canceled read there has the work of both layers.
