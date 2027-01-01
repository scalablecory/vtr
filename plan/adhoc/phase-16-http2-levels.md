# HTTP/2's part of 0293's step 4: where a stream's bytes are, and who lets them go

The table that the code was written from
(`libraries/net/http2/include/vtr/http2/detail/server_posts.hpp` and the files beside it),
accepted by the lead on 2026-12-31 after a fresh reader's eight findings. The decision is
[0293](../../design/decisions/0293-more-write-and-flush.md), items 1, 2, 12, 13, 14 and
17. A true `flush` (items 3 and 4) is step 7: here a handler's `flush` says that the
connection's loop has the bytes.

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
   windows are open. The write inside the receive loop is `io::more`.
4. **What is owed.** A write with `io::more` owes one with `io::write`, and the loop makes
   it before every other wait, also without bytes. `io::write_all` writes nothing for no
   bytes, so the loop calls the stream's `write` itself.
5. **No walks over all streams.** The marks are bits, one for each slot, and the streams
   that can send stand in lines, one pair for each urgency. A SETTINGS that changes all
   windows walks all streams once.
6. **Several writers of text** stand in line, each with its place in its own frame. A
   write that fits into the buffer stays whole. A longer one may have another's bytes
   between its parts.
7. **The last post doesn't hear the stop.** `write_timeout` bounds it, and the loop's end
   refuses all posts, also one made later.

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
| the server's stop, the handler goes on writing | goes | goes | a post in the middle hears it: R | goes | goes, or `window_timeout` |
| the server's stop, the handler returns | the end goes | held and end go | - | the last post waits its turn | the same, `write_timeout`, then R |
| the loop ends (failed write, refused frame) | every handler stopped, every post refused at once, in line too and made later | same | same | same | same |

With rooms (0294) the same states hold for the slices of the stream's list. The room that
text began goes back when the loop takes its bytes.

## Who waits for whom

| Waits | For | At most | What wakes it |
|---|---|---|---|
| the loop's read | the client, or `wake()` | its own times | the first setting of the state, which is looked at before the next read |
| the loop's write | the layer below | `write_timeout` | TLS and TCP complete an `io::more` themselves |
| a handler in a post | the loop's turn with the piece before it sent | `write_timeout` | the loop taking it; the loop's end |
| a handler in line | the post before it | the same, from its own start | the loop taking that; who leaves the line, destroyed too, calls the next |
| TLS's held bytes | the loop's next write | the loop's pass | what is owed, before every other wait |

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

`web_server_units_test`, eight streams that write 20 pieces of 50 bytes, over TLS, before
and after: with a pause between the pieces 6 and 21 segments; without one 6 and 21 too,
and 49 and 52 for 64 streams. So with eight busy streams a pass is a segment of 472 bytes,
as with `io::write`: each pass is a turn of its own, and no later one joins it. An answer
of 200 KiB goes in 144 segments instead of 145.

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
