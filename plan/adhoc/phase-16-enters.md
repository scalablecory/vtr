# System calls of io_uring: what a request makes, and which could go

For M6's step 5 (the owner, 2026-12-30: "coalescing to maximally sized packets and making
use of any batching when we write"; "in full optimal sized batches"). The counter and row
1 are built, the rest is a proposal. Each row below says what shows it, and that is a
count, no clock.

What is left to do, of the item "Coalesced, batched writes" in
[phase 16](../phase-16-performance-loop.md):

- [ ] `http`'s watch for a client that leaves becomes the next request's read, in HTTP/1.1
      and HTTP/2: no cancel, and one receive for each request (row 3, with its table of
      ends). After the rooms, by who has `http` and `http2`.
- [ ] Later: RIO's receives wait for the sends of the same stream (`RIO_MSG_DEFER`;
      "Windows").

## What `me` made before row 1

`suite_trace.py vtr --count-operations` on one processor, 5 s, at a load of 4 to 9 (trials
of the tool, no results of the server). `me` asks memcached for the session and nothing
else.

| | calls | in the loop's pass | sleeps | operations | receive, send, cancel |
|---|---|---|---|---|---|
| HTTP/1.1, 1 connection | 6.53 | 4.24 | 2.29 | 6.53 | 3.26, 2.29, 0.98 |
| h2c, 1 connection | 6.06 | 4.01 | 2.05 | 6.06 | 3.03, 2.06, 0.98 |
| HTTP/1.1, 16 connections | 4.74 | 3.26 | 1.47 | 5.91 | 2.90, 2.01, 0.99 |

No other reason for a call came up, but for 1 to 69 calls for waiting completions: no
`flush`, no full queue, no close, and **nothing was ever left to submit just before a
sleep**. A timer has no call: its time is an argument of the sleep.

With one connection the counts are whole numbers for each cancel, which a request makes
once: 4 passes, 2 sleeps, 2 sends, 3 receives; and each further round trip is 1 pass with
a receive and a send, and 1 sleep (4,818 cancels and 1,666 such trips give 20,938 passes,
11,302 sends and 16,120 receives exactly). The trips are suspected to be sessions that
memcached had not. The order, read from the code and not recorded:

| | Call | What is in it | Why |
|---|---|---|---|
| 1 | pass | receive on the client's connection; send to memcached | while a handler waits, `http` listens whether the client leaves (`watch_peer`) |
| 2 | sleep | | until memcached answers |
| 3 | pass | next receive from memcached; cancel of the receive in 1 | the handler ended, and `http` awaits the end of the watch (`pause_watch`) before it answers |
| 4 | pass | send of the answer | |
| 5 | pass | receive of the next request | the send ended within 4, which resumed the connection |
| 6 | sleep | | until the client asks |

HTTP/2 makes the same six: its connection's read is canceled when a handler ends
(`http2/server.hpp`, `waking`).

## Which could wait, by 0293's levels

| Call | May it wait? | What is later then |
|---|---|---|
| Pass with a `write` or `more` (1, 4) | until the core sleeps, as 0293 says | nothing when the core has nothing else to do; else one pass, 64 resumptions at most |
| Pass with receives and cancels alone (3, 5) | yes, no level speaks of them | bytes that came meanwhile are seen a pass later, never after a sleep |
| A `flush` | no | the write returns before the kernel has it, which is its promise |
| Full queue | no | the next operation has no place |
| Close | the cancels could go with the pass | the descriptor and its slots stay a pass longer; rare, so left alone |
| Sleep | it is the wait | |

## What was known

- **GAP-27 item 4 and WR-I1** (12k, "one enter instead of two when a loop pass both
  submits and waits"): `wait()` flushes and then sleeps, so "every request pays both". Two
  calls are right, the place is not. `event_loop` always polls before it waits, and
  `poll()` has submitted everything by then: a repair in `wait()` alone saves **nothing**
  here (the count above is 0). `poll()` has to leave the operations for `wait()`.
- **There already:** `SINGLE_ISSUER`, `DEFER_TASKRUN` and `TASKRUN_FLAG` with fallbacks; a
  send with its shutdown linked; multishot accept; provided buffers (`tcp_exchange_stream`
  alone); zero-copy sends, off.
- **Measured and declined:** `COOP_TASKRUN` in place of `DEFER_TASKRUN` and 50 us of
  spinning (`research/benchmarks/m2.md`); multishot receive, some 4 % for a message; a
  registered socket descriptor, no difference; `MSG_RING` as a doorbell, 0.5 us (`uring`'s
  README). `SQPOLL` needs a second thread and was not recommended.
- **Never tried:** a registered ring descriptor (GAP-27 item 6). It makes each call
  cheaper and none fewer, so counting can't judge it.
- The installed header has all that the rows below need (`IORING_ENTER_EXT_ARG`,
  `IORING_RECV_MULTISHOT`, `IOSQE_CQE_SKIP_SUCCESS`).

## What it would make, smallest first

Calls and operations for one `me` alone. Rows 1 to 3 follow from the order above, so each
is as sure as that order; row 4 is suspected.

| | Change | Calls | Operations | The test that shows it |
|---|---|---|---|---|
| | today | 6 | 6 | |
| 1 | **Submit and sleep in one call.** `poll()` takes what has completed and leaves new operations once; `wait()` submits them with its sleep; a pass that finds some left from the pass before submits them. 5 and 6 become one. 1 and 2 don't: a send ends within the call, so that call comes back at once | 5 | 6 | `uring_counts_test`: a receive and a sleep are 1 call; a write behind 200 ready tasks goes after one further pass; a submission that the kernel cuts short sleeps 1 ms at most; `flush` unchanged |
| 2 | **The answer doesn't wait for the watch's end.** `http` sends it in the turn in which it cancels. 3 and 4 become one | 5; 4 with row 1 | 6 | a case over a counted ring: a handler that waits, then its answer: cancel and send in 1 call |
| 3 | **The watch stays and becomes the next request's read**, in place of row 2. No cancel, no second receive. HTTP/2: the handler's end wakes the loop without canceling its read | 4, with or without row 1 | 4 | the same case: 0 cancels, 1 receive for each request; a client that leaves is still seen; a pipelined request is whole |
| 4 | **Sends without a completion** when they succeed, so that the sleep isn't cut short: 1 with 2, 4 with 6 | 2 | 4 | needs an answer first: who tells the writer, and who holds its buffer? Without one it isn't built |

Two calls are the floor: a request waits twice.

- **Decided by the lead (2026-12-31):** row 1 now; row 3 in place of row 2, after the
  rooms; row 4 stays the open question.
- **No time is promised.** A call took 10.6 us at most while it was watched, but that is
  an average with the work in it (the send itself, the sleep's switch). What a
  call costs beside its operations was not measured, so calls saved times 10.6 is no gain.

## Row 1, built

What the kernel gives back was asked first (`uring_kernel_test`, kernel 6.18, each of the
three ways in which a ring is set up). A call that submits and waits returns the number of
operations that it took, whatever ended the wait: also when the time ran out and when a
signal came. Taken fewer than it was told of, it doesn't wait.

**`uring` alone saves nothing**, other than this page said before. `me` on one connection
made 6.69 calls with it (4.32 passes, 2.37 sleeps, no operation in any sleep). A record of
the calls said why: `event_loop` took "a task ran" for progress, went round once more
before each sleep, and found nothing in that pass. The pass of the task leaves its
operations, and the empty one submits them. So the loop changes too: it goes round again
when a source had something or a task is ready.

**Does a program sleep now although it has work?** Tried with code that is not in the
tree: each sleep was cut to 20 ms, and one that lasted all of it, though the next pass
found something, was counted. "Planted" is the fault itself: after a task, a wait that
doesn't look.

| Source | Sleeps after a task | Of them whole | Then something found | Planted: found, of whole ones |
|---|---|---|---|---|
| `uring`, 30 tests | 1,218 | 32 | 0 | 13 of 15 |
| `uring`, `hello_web`, 216,000 requests | 562,398 | 0 | 0 | not run |
| RIO, 20,000 datagrams to and fro | 19,976 | 0 | 0 | 63 of 63 |
| IOCP, the same | 19,971 | 0 | 0 | 63 of 63 |

A cut of 2 ms was of no use: on a busy computer a completion is noticed 2 to 12 ms late.

**The same in the web app's images**, each with 604 requests and then 20 s of rest. A
frame that the virtio card had sent is not counted as found, since its interrupt is off on
purpose: the next pass takes the buffer back, and a full ring has the stack's deadline.
"Planted" is a wait that doesn't look, at every sleep here, since few come after a task.

| Image | Sleeps | After a task | Of them whole | Then something found, in all sleeps | Planted: found | Passes for each sleep, 401 requests one by one |
|---|---|---|---|---|---|---|
| KVM | 1,979 | 3 | 3 | 0 | 238 | 2.0 (old rule: 2.0) |
| KVM, `1core` | 1,972 | 3 | 3 | 1 | not run | 2.0 |
| AArch64, virtio | 1,871 | 4 | 3 | 1 | 83 | 2.9 |
| AArch64, GEM | 1,962 | 43 | 22 | 1 | 30 | 3.1 |

The three finds had the interrupt's own flag set beside the frame: it came in the last
moment of the sleep, or while QEMU's processor was late (8 and 2 ms). So none was missed.
**The new rule saves an image nearly nothing:** its requests are answered inside the
stack's poll, and a task ran before 3 to 43 sleeps of some 1,900.

**What this trial can't see** (from a reader of the code, who found two sources and an end
of the loop that it had passed over):

- A poll that does work and returns false. The look before the sleep did the work, and the
  count read the answer. SDHCI, which waits for a busy card, and the GEM, whose start is
  lost while its transmitter stops, were of this kind. Both have a `next_deadline()` now.
- What is left when the loop ends: no sleep comes after it. A TAP's last frame was lost
  so; `close_fd` submits what was left.
- The time between the last look and the sleep, and a fault that heals within 20 ms.
- Slow registers: QEMU and the models do at once what a chip takes time for. And several
  cores at once, on real hosts under load.
- The row of `hello_web` proves little: no sleep there was whole, so none could have been
  found wrong, and the fault was not planted.

**What a request makes now**, counted as above (a trial, no result of the server):

| | calls before | calls now | in the pass | sleeps | operations | load |
|---|---|---|---|---|---|---|
| `me`, HTTP/1.1, 1 connection | 6.53 | 5.09 | 0 | 5.09 | 6.07 | 5.6 |
| `me`, h2c, 1 connection | 6.06 | 5.08 | 0.0002 | 5.08 | 6.06 | 12 |
| `me`, HTTP/1.1, 16 connections | 4.74 | 3.42 | 0.26 | 3.11 | 5.73 | 7.6 |
| plaintext, 16 connections, 20,000/s | 1.79 | 1.34 | 0.27 | 1.07 | 2.01 | 7.2 |
| plaintext, 16 connections, all it can | 0.128 | 0.113 | 0.008 | 0.105 | 1.75 | 5.0 |

One connection makes the 5 calls that row 1 promised, and the further trips of above.
`hello_web`'s image is 16 bytes of code smaller on KVM and as large as before on AArch64.
With several connections the count falls as the computer gets busier, since more of them
share a call: at a load of 13, 16 connections made 0.60. So those rows say little beside
each other.

## Row 3: the watch that becomes the next read

Decided by the lead (2026-12-31): yes in principle, in place of row 2 and on every system,
after the rooms, by who has `http` and `http2`. What is known of its ends, read from
`watch_peer` and `pause_watch` (`http`) and `read_more` (`http2`), nothing tried. "The
read" is the one that waits in the kernel while a handler runs and that nobody cancels any
more.

| What happens | While the handler runs | While the answer goes out | Once it has gone |
|---|---|---|---|
| Nothing comes | the read waits | still: a stream may read and write at once | it is the read for the next request. It was begun without a time limit, so the idle one has to be put on a read that runs already |
| Bytes come (a pipelined request) | committed behind this request, and the watch ends, as today: who leaves after that is not noticed, as today | the same, **new** here: what the answer's level said (`more` while a whole next request is here) was decided before they came, and stays | no read: the next head is parsed from what is there. A part of a head: the head's time limit begins, not the idle one |
| The client left (reset) | the handler's stop is asked for, `last_` is set | **new:** today nothing reads here and the send itself fails. The read may say so first: it sets `last_`, and the send ends by itself, for its buffer is the kernel's until then | the connection ends |
| A half-closed client (it sent all and reads on) | counts as gone: the stop is asked for, and what the handler still answers is sent | **new:** its end is there before the answer has gone. The answer goes out whole, then the close | the connection ends without another read |
| The server stops, or the answer says `close` | the handler's stop, not the read's | the read is canceled once the answer has gone | canceled and awaited before the connection's frame goes: the one cancel that stays, one for each connection |
| The handler throws, or the answer is refused (503) | as an answer | | |

**The borrowed buffer.** The read writes into the spare room of `in`, and the request's
head and body are views into the front of the same buffer. Three things move or release it
today while no read is under way, and each has to be settled first:

- `drop_request` and the body's `compact` slide what is behind the request to the front.
  With a read in the kernel they must not: the kernel holds an address. So the next
  request lies behind the last one, and when the spare room falls below some least size
  the read has to be canceled after all. That limit needs a test at it.
- An idle connection gives its buffer back (the rooms). A read that holds one can't be the
  read of a connection that is idle for long, unless it is one that holds none
  (`tcp_exchange_stream`, `wait_readable`). **This decides whether row 3 is for every
  connection or for a busy one**, and is the reason why the rooms come first.
- An answer built in front of the request's own buffer (`rs.forwarded_`) takes that buffer
  away as a lease. With a read under way in it, that is a copy, or the cancel.

**The body's reader** shares the watch: it ends it before a read of its own and begins it
again after. A request whose body is not here whole keeps that; only the last watch, after
the body's end, stays. **A handler that takes the stream over** gets it without a read in
the kernel: cancel and await, as today.

**HTTP/2** has no request that borrows: the read owns `in_`'s lease while it runs. There
it is the loop: the connection's coroutine awaits the read and nothing else, so a
handler's end has to cancel it to be heard (`wake()`). Row 3 there is an await that ends
by either of two, the read or a handler, and leaves the read where it is. Its ends:

- Bytes and a handler's end in one pass: both are true at the next turn, and the read's
  result is kept until somebody takes it.
- A client that left while a handler ends: the answer is tried and fails, then the read's
  end is seen, as today.
- The time limits (`idle_timeout`, `read_timeout`, `head_timeout`) are chosen when a read
  begins, by whether handlers run. One read then outlives that, so the first handler's
  beginning and the last one's end set them anew. **A hang would come from here.**
- The connection ends while the read is under way: cancel and await, once, as today.

**To count:** 0 cancels and 1 receive for each request on the client's connection, for
HTTP/1.1 and h2c; `me` then has 4 operations. A case for each cell that says "new".

## Windows

Not the same shape. **RIO** comes near: sends are queued in memory shared with Windows,
each stream with sends is committed once before the port sleeps, and completions are read
without a call. But a receive is handed over at once, a call for each (`RIOReceive`
without `RIO_MSG_DEFER`), and the sleep is a call of its own behind `RIONotify`; no call
joins them, or joins two streams. Deferring the receives with a stream's sends is the one
thing to look at there. **IOCP** has no queue: each `WSASend` and `WSARecv` is a call, a
pass with something under way asks the port without waiting
(`GetQueuedCompletionStatusEx`, 0 ms), and the sleep asks again. So row 1 has no
counterpart there, and row 3 would save its two calls on every system. This paragraph is
read, not counted.
