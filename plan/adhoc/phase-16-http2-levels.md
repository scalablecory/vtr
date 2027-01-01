# HTTP/2's part of 0293's step 4: where a stream's bytes are, and who lets them go

The table that the code was written from
(`libraries/net/http2/include/vtr/http2/detail/server_posts.hpp` and the files beside it),
accepted by the lead on 2026-12-31 after a fresh reader's eight findings. The decision is
[0293](../../design/decisions/0293-more-write-and-flush.md), items 1, 2, 12, 13, 14
and 17. Since then a handler's `flush` that says true has sent the bytes ("A flush doesn't
lie" below). It still goes through the connection's loop. Whether a flush can do without
the wait (items 3 and 4) was step 7, whose design is at the end: it isn't built (the lead,
2026-12-31).

## The design

1. **One state: a stream has something that the loop hasn't taken and nobody waits for**
   (`held`). Each write that leaves bytes behind sets it, at every level, and so does one
   whose body is dropped (HEAD, 204, 304). The first setting marks the stream's slot and
   wakes the loop.
2. **The loop takes what the marks name:** the head if it hasn't gone, then the piece that
   a writer waits with, then what is held, each of the two only while the piece before is
   sent. What must wait keeps its state and is marked again when that piece has gone.
3. **The level below.** `io::more` when something is left that may go now, else
   `io::write`. Left is: a stream, a head, an answer or a control frame that found no room
   in the output buffer; and a piece that went whole with more behind it while both
   windows are open. The write inside the receive loop is `io::more`. Before an
   `io::write` the tasks that are ready may have a round ("The rounds").
4. **What is owed.** A write with `io::more` owes one with `io::write`, and the loop makes
   it before every other wait, also without bytes. `io::write_all` writes nothing for no
   bytes, so the loop calls the stream's `write` itself.
5. **No walks over all streams.** The marks are bits, one for each slot, and the streams
   that can send stand in lines, one pair for each urgency. A SETTINGS that changes all
   windows walks all streams once.
6. **Several writers of text** stand in line, each with its place in its own frame. A
   write that fits into the buffer stays whole. A longer one may have another's bytes
   between its parts.
7. **No post hears the stop,** nor does `send_room()`. From the stop on, all that is left
   of the streamed responses has one `write_timeout`, and then it is reset. One time
   serves the connection; a head that goes after the stop starts it anew, so a response
   has at least that long, and the streams that had not begun can prolong it once each:
   streams open at the stop times `write_timeout` at most. A refusal's page counts as a
   response here. The loop's end refuses all posts, also one made later. HTTP/1.1 gets the
   same rule and the same time for handlers with rooms (phase-16-details.md, "The stop,
   one rule").

## States and events

N: nothing is held. H: held. P: posted, a handler waits. Q: taken, being sent. W: as Q
with a window shut. H and P can stand beside each other and beside Q or W. D: a response
without a body, in the same states without bytes. R: reset.

| Event | N | H | P | Q | W |
|---|---|---|---|---|---|
| write `more`, fits | H, wakes | H | H behind P; the loop takes P first | H beside Q | H beside W; the loop takes nothing and forgets nothing |
| write `more`, buffer full | P | P | waits in line, then P | P beside Q | P beside W, `write_timeout` at most, then R |
| write `write` or `flush` | P | P, all held go | in line, then P | P | P |
| write, D | H without bytes, says true | H | - | - | after the head has gone: false |
| write after `finish()` | false | false | false | false | false |
| the loop's turn | - | head, then Q; D: the head ends the stream | Q, the handler is woken, H behind it stays | DATA; N when empty | nothing, and isn't left |
| the head is refused (status, fields) | - | the answer goes in its place; the held bytes are dropped, the next write says false | the same, and the post is refused | - | - |
| no room in the loop's buffer | - | stays; left | stays; left | stays; left | - |
| the window ends with the last byte of the piece, H behind | - | - | - | N, H stays; not left | - |
| the window opens | - | - | - | - | Q; what stands behind it is taken in the next pass |
| SETTINGS changes windows | - | - | - | W, or stays | Q, or stays |
| the handler returns | the end is posted | held bytes and end in one post | can't be | end behind Q | end behind W |
| the handler throws, head not gone | 500 | 500, held dropped | - | - | - |
| the handler throws, head gone | R | R | - | R | R |
| the client resets | R, handler stopped | R | R, all in line refused | R | R |
| `abort()`, refused memory | R (503 before the head) | same | same | R | R |
| the server's stop, the handler goes on writing | goes | goes | goes | goes | goes, or R when the window stays shut for `window_timeout` (`write_timeout` when that is zero) |
| the server's stop, the handler returns | the end goes | held and end go | - | the last post waits its turn | the same |
| a `write_timeout` after the stop | R, when the head has gone | R | R, all in line refused | R | R |
| the loop ends (failed write, refused frame) | every handler stopped, every post refused at once, in line too and made later | same | same | same | same |

With rooms (0294) the same states hold for the slices of the stream's list. The room that
text began goes back when the loop takes its bytes.

## A flush doesn't lie

The loop's `io::write` gives the bytes to the layer below, which may keep them until its
turn ends; the handler can go on in the same turn and compute for long. On the native
stack this is so for one that runs behind the loop in the same row of ready tasks
(`http2_rooms_test`, "on the native TCP stack a flush"). So the connection notes where the
bytes below are:

| | On the wire | Kept | Flushing: a write with `io::flush` is under way |
|---|---|---|---|
| a write with `io::more` or `io::write` begins | Kept | Kept | can't be: one write at a time |
| a write with `io::flush` begins | Flushing | Flushing | can't be |
| it completes | | | On the wire; all who wait go on |
| a flush, its bytes not taken | the write that has them is `io::flush`; it waits for that | the same | the next write is; the same |
| a flush, nothing of its own left | true at once | an empty `io::flush`; it waits for that | waits for the one under way |
| the loop ends | false | false | false, all who wait too |

## Who waits for whom

| Waits | For | At most | What wakes it |
|---|---|---|---|
| the loop's read | the client, or `wake()` | its own times | the first setting of the state, which is looked at before the next read |
| the loop's write | the layer below | `write_timeout` | TLS and TCP complete an `io::more` themselves |
| a handler in a post | the loop's turn with the piece before it sent | `write_timeout` | the loop taking it; the loop's end |
| a handler in a flush, its bytes taken | a write with `io::flush` to complete | `write_timeout` | that write; the loop's end |
| a handler in line | the post before it | the same, anew with each piece that the loop takes | the loop taking that; who leaves the line, destroyed too, calls the next |
| TLS's held bytes, and the loop's own | the loop's next write | 16 rounds | what is owed, before every other wait |
| the loop, in a round | the tasks that are ready | one turn of each | the executor; it is in the same queue |

## What changed for a program

- **Head and length.** A handler that writes and then awaits has its head sent after that
  turn: no `Content-Length` unless it declared one, and a throw afterwards is a reset, not
  the 500 of its `failure_response`. A handler that never suspends sees no change: one
  DATA frame with the end.
- **A body that fails (408, 413)** after the first turn of writes no longer gives that
  status.
- **HEAD** of such a handler answers after the same turn. A write says false once that
  head has gone, so a page without an end stops.
- **`window_timeout`** counts for bytes written with the default too: a slow chat behind a
  shut window can be reset.
- **More frames when idle**, fewer waits: row a of 0293's "What step 4 is judged by".
- **The end** of an answer whose bytes have all gone is an empty DATA frame of 9 bytes.

## What the segments say

`web_server_units_test`, 8 and 64 streams that write 20 pieces of 50 bytes with
`io::more`, over TLS, as records and segments:

| | Before the states | Without the rounds | With them |
|---|---|---|---|
| 8 streams, no pause | 3, 6 | 21, 21 | 4, 8 |
| 64 streams, no pause | 17, 49 | 18, 52 | 18, 49 (the last alone is short) |
| 8 streams, a pause after each piece | 3, 6 | 21, 21 | 21, 21 |

An answer of 200 KiB goes in 144 segments instead of 145.

## The rounds

**Why eight busy streams sent a segment for each pass,** from a run that noted each
write's level and whether tasks were ready: each was an `io::write` with the handlers
ready behind the loop. At `look_behind` none of them had written again, so nothing was
left and the connection redeemed what it owed. Neither the pass's end nor the write's
completion wakes the handlers: they had yielded, and stood in the ready queue the whole
time. So TLS and TCP did what they were told.

**What the loop does now** (`another_round`). Instead of an `io::write` it lets all that
is ready run once, and takes the marks again. It does so when the pass brought bytes that
were written with `io::more`, and nothing that may not wait: an end, a `write` or `flush`
of a handler, a control frame. It stops at the first round that brings nothing. From 4,096
bytes on, what is there goes down with `io::more` before the round, so a full packet
doesn't wait; kept until the output buffer was full, 64 streams took 51 segments and not
49, in as many records.

**The bound.** Let a byte be in the output buffer, or with the layer below after an
`io::more`. Each pass ends with a write without `io::more`, which lets it go, or with one
round. Only that write sets the count of rounds back, and with 16 there is no further one.
So the byte waits for 16 rounds at most, each of which runs each task that is ready once.
No timer and no peer is waited for, and no size is in the argument. A packet's filling
alone would be no bound: a handler that brings one byte each time brings 10 with the frame
head, and would hold another's bytes for 145 rounds. With 16, streams that together bring
90 bytes a round fill their packets.

**What it costs.** 24 to 74 instructions for the streamed answers below, and nothing for
an answer that ends in its first pass. A core with no ready task makes no round, so a lone
event stream pays none. `http2` names no executor: a timer service that has `has_ready()`
and `yield()` gives rounds, and another gives none.

## What the states cost

Instructions of a streamed answer (`http2_stream_bench`, linux-clang) before and after:
one row 26,840 and 26,956, ten rows 29,847 and 30,053, eight streams at once 168,524 and
170,816; in a room 27,501 and 27,603, 30,653 and 30,727, 175,279 and 176,503. A connection
has 24 bytes more, and 88 with the lines: 109,168 in all.

## What the lines cost

Instructions for each small answer, `next_stream()` by a look at every stream before, and
by the lines after: 3,124 and 3,153 for one stream alone, 3,091 and 3,045 for 8, 4,993 and
4,055 for 64. A served answer as a whole costs 86 less alone. The 29 more of one stream
alone were accepted by the lead.

## Step 7: a flush without an await

A proposal of the worker's, read from the code on 2026-12-31. Nothing of it was built or
measured. The lead accepted its advice the same day, and the record says so.

**The question.** A handler writes a slice with `io::flush` and then computes for long:

```cpp
out.write(buf.slice(0, n), io::flush);   // today: leaves when the handler next waits
compute();

out.write(buf.slice(0, n));              // today: has left when the flush returns
co_await out.flush();
compute();
```

Shall the first form send before `write` returns?

**The advice: no code.** `co_await out.flush()` does it, and the guides of `http2` and
`web` say so. The first form could keep its promise only sometimes, and its `bool` could
not say when. What is worth building is the other half of step 8: over HTTP/3 the awaited
flush does not send either ("What HTTP/3 lacks").

### Who could send when the loop isn't running

The caller itself, on the handler's stack: take the stream's marks, write its frames into
the output buffer, and start a write that nobody awaits. What that meets depends on where
the loop stands at that moment:

| The loop | What the flush finds | Could it send |
|---|---|---|
| waits for the client (`read_more`) | no output buffer, for it went back to the pool | yes, with a buffer and a frame, either of which may be refused |
| is in a round (`another_round`) | perhaps frames of other streams, already encoded | yes, all of them: HPACK's state fixes their order |
| **is below us on the stack:** a handler's first run starts inside `on_event`, at its request's HEADERS | the loop amid its input; it writes later in the same turn | only if the loop then expects a write that it didn't start, at each place where it writes |
| waits for its own write to end | the output buffer is gone with that write | **no** |
| waits for room or for parked DATA | as in the first row | yes |
| is over | nothing | no, and the write says false |

The third row is the common one, not the odd one: a handler that sends a first line and
then computes does both in its first run.

### And below the loop

| Layer | A write with `io::flush` that nobody awaits | When an earlier write is under way |
|---|---|---|
| TLS | `ensure_pump()` seals and writes at once, on the caller's stack | the pump waits for the transport: the bytes lie unsealed until that write has ended |
| our TCP | segments go out inside the call, as far as the windows and the 16 KiB ring let them | a write waits only for room in the ring; what makes room is an ACK, read by `poll()` |
| io_uring | submitted inside the call | "a flush behind another write goes when that one was taken": by the completion, which only the ring's poll reads |
| RIO | handed over inside the call | goes too while one of the stream's places is free (`sends`, 2 by default, 4 at most) |

So a second flush in one computation stays where it is on io_uring, and on RIO from the
third on. Nothing can change that without polling the ring from inside a handler. The
loop's own write is the same case: of a page whose first buffer is on its way, no flush
passes before the handler waits.

### States and events

What the code would have to hold, were it built: who sends, for each connection.

| Event | Nobody sends | The loop sends | A flush sends |
|---|---|---|---|
| a flush | it starts | marked; goes in the loop's next write. **The promise is broken, silently** | the same |
| the loop wants to write | it writes | - | it must wait for an operation that isn't its own: a new wait, in each of its writes |
| the write ends | - | as today | the output buffer goes back, the loop is woken, `write_timeout`'s timer ends |
| it ends short, or fails | - | as today | a part is left, or the connection is broken: the loop has to go on with that |
| the client resets the stream | nothing | nothing | the frames go all the same, before the RST_STREAM |
| the stop | as today | as today | counted into the one `write_timeout` after it |
| the loop ends | - | - | it waits for the operation, which holds the buffer (0119) |
| memory is refused | marked; the loop sends it | the same | the same |

Seven cells are new. The last column is a second writer, which our TCP answers with a
panic when two writes meet, and which 0294 turned down for HTTP/1.1.

### Priority and windows

- **Priority.** Only the caller's stream could be framed; frames of others that are
  encoded already go first. Item 6 allows passing the rest. But a handler of low urgency
  that flushes before each step then goes before urgent ones that are ready, each time.
- **Windows.** What the client's window holds back stays, in both forms. A WINDOW_UPDATE
  is read by the loop, so during a computation no window opens: a page over 65,535 bytes
  may stop there, whatever its level.

### What it would cost who never flushes

- **In the connection:** a mark for who sends, its operation and that operation's timer.
  Not sized.
- **In the loop:** a branch before each write, for every program that streams.
- **In the image:** the level is a value at run time, so every program with rooms would
  link the sender, used or not. The nearest thing that was measured, "A flush doesn't
  lie", is 2,288 bytes in `hello_web_hyperv`, and `event_writer::flush()` as a function of
  its own was 2,672.
- **On the stack:** HTTP/2, TLS, TCP and the card's driver below the handler's own
  frames, in images with small stacks.

### What the awaited form lacks

- **It is later** by what stands in front: the tasks that are ready have their turn, the
  ring or the stack is polled once, then the loop writes. If one of those tasks computes
  for 10 ms, so long does the flush wait. Sending inside the call would pass it. But such
  a task holds back every connection of the core, and a flush mends that for one.
- **A plain function can't await.** A compressor that calls back with its progress has no
  other form. But our own rule (`.claude/rules/code.md`) has what computes for longer than
  half a millisecond cut into steps with a wait between them, and at each wait what was
  written goes by itself, with any level.
- **Nobody asked.** A search of `examples/`, `platforms/` and `showcases/` finds one
  handler that flushes its response (`examples/hello-web/qns/qns.cpp`, its head), and it
  awaits. The sketch of 0294 with `io::flush` computes nothing afterwards: its bytes go
  as its handler returns.

### The other versions

- **HTTP/1.1, text:** `co_await out.write(text, io::flush)` and `flush()` write to the
  stream from the handler's own coroutine, so they have it already.
- **HTTP/1.1, slices (0294):** the connection's coroutine sends, and it runs when the
  handler suspends. It would need the same second sender. The table is smaller, for there
  are no other streams and the connection always waits for the handler at that moment; but
  held answers go first, and a small answer would lose its `Content-Length` and its one
  send. The awaited flush is enough there too.
- **HTTP/3:** the driver would have to make packets from inside a handler, which can lie
  below it on the stack, past its turns and its congestion window.

### What HTTP/3 lacks

`response_stream::flush()` of `http3` sent the head if it hadn't gone, and returned
without giving the driver a turn. So `co_await out.flush(); compute();` sent nothing
before the computation, and said true. Item 3 promises more, and the other two versions
keep it. The repair needs no sender in the handler: the flush waits until the driver has
had this connection's turn. It is built, by the rows of
[step 8's first part](#step-8-first-part-http3s-awaited-flush).

### What was written instead

- **Item 3, a sentence:** "At an HTTP response the promise is the awaited `flush()`'s,
  and that of an awaited write with `io::flush`. A slice's `write` doesn't wait, so with
  `io::flush` it goes before what is only `more`, at the handler's next wait."
- **Step 7's row:** closed without the change. What is left of it is item 13 for
  HTTP/1.1, which rooms bring.
- **Step 8's row:** "the awaited flush waits for the driver's turn" in place of "inline
  flush".
- **The guides:** `http2`'s and `web`'s show the awaited flush before a long computation.
  `http`'s says it of text, and gets the same for slices when it has rooms.

### What is not known

| Question | What would show it |
|---|---|
| What the awaited flush costs in instructions and system calls beside the write alone | a row of `http2_stream_bench`, and the events' count of `io_uring_enter` |
| How late it is on a busy core | a handler that flushes behind 64 that are ready, by time and place in the queue |
| Whether a real program computes without a wait behind a flush and can't be cut into steps | one that somebody brings; then this section is the start, and its third and fourth rows are the work |

## Step 8, first part: HTTP/3's awaited flush

**The rule.** `flush()`, and an awaited write with `io::flush`, say true when each byte
that the response wrote before the call, its head too, has been in a datagram that the
socket or the card took. What is lost on the way after that was on the wire all the same,
and QUIC sends it again.

**Who waits for whom.** The handler waits for the driver. QUIC knows which bytes of a
stream have been in a packet (`connection::unsent`, new), and the driver tells the server
after each turn that the turn's datagrams are with the socket (its `sent`, which only a
watch had). There every handler of this connection that flushes is woken, and looks again.
So two streams that flush at once wait for one turn. The handler is resumed by the
executor and never inside the turn.

A packet is made before it is sent, and the driver suspends between the two. A flush that
comes then finds nothing unsent in QUIC and has to wait all the same: the server notes
that the connection is in its turn.

| What happens while it waits | What the flush does |
|---|---|
| nothing else | true after the connection's next turn |
| the client's window for the stream or the connection is shut, or the congestion window is full, or the client's address isn't proven (three times what it sent) | it waits. Each byte that gets into a packet starts `write_timeout` anew. When that runs out, the response is reset and the flush says false, as a write beyond the window does today (`write_timeouts`) |
| no buffer for a datagram | the driver keeps the turn and tries again after 1 to 16 ms; the flush waits, in the same bound |
| the socket refuses a datagram that is made, for want of room or for what ICMP said of an earlier one | the packet counts as lost, and QUIC sends its bytes again; in which packet, nobody knows. So the flush of each response that runs on the connection then waits until the client has acknowledged all that the response wrote. That is later than need be, by a round trip, and rare |
| a datagram is lost on the way | nothing: it was on the wire |
| the client resets the stream, or the connection ends | false, at once |
| the rest of the request is malformed, which resets the stream | false, at once: what was written was thrown away |
| the head refers to QPACK inserts, which go on the encoder's stream | they count with the response's bytes, for the client can't read the head without them |
| it stands behind `finish()` | the end of the stream counts as one byte |
| the next turn begins before the handler is resumed | nothing: the answer is noted when the turn's packets have gone |
| the server's stop | it isn't heard: a last word with its flush goes out. What ends the connection in the end (`drain_timeout`) ends the wait |
| a second flush on another stream | both are woken by the same turn |
| the response's status is refused, or it has failed | false, with no wait |
| all is gone already | true, with no wait |
| no memory for the flush's own frame | the call throws `out_of_space`, as each awaited call does, and nothing was said. The wait itself takes none |

**What may never come.** The wait has one bound of its own, `write_timeout`. Its waker is
the turn's end, and a turn comes by the write's own wake, by an acknowledgment, a window
or a timer of QUIC's. None of them is asked of the handler.

**Who pays.** A server whose handler doesn't stream has neither the hook nor the marks.
One that streams and never flushes has the hook after each turn, a walk over the
connection's running handlers.
