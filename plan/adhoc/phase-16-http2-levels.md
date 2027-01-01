# HTTP/2's part of 0293's step 4: where a stream's bytes are, and who lets them go

The table that the code was written from
(`libraries/net/http2/include/vtr/http2/detail/server_posts.hpp` and the files beside it),
accepted by the lead on 2026-12-31 after a fresh reader's eight findings. The decision is
[0293](../../design/decisions/0293-more-write-and-flush.md), items 1, 2, 12, 13, 14
and 17. Since then a handler's `flush` that says true has sent the bytes ("A flush doesn't
lie" below). It still goes through the connection's loop: a flush that is no wait (items 3
and 4) is step 7.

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
   response here. The loop's end refuses all posts, also one made later. HTTP/1.1 has the
   same rule with its `linger`, for its server stops a handler only after the last answers
   had their time.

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
