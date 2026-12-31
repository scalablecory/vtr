# Scratch: HTTP/2's part of 0293's step 4, before its code

For the fresh reader. Removed before the report. "Rooms" is 0294 as it stands on its
worker's branch at 31585bdb7, not on main; the code below is that branch's.

## The record's items

- 1 and 2 (what `more` and `write` promise): used as they are, towards TLS and from the
  handler.
- 12 (dry; owes): built here for the connection's loop.
- 13 (a short write is visible): built here for HTTP/2's streaming handler. HTTP/1.1's
  stays in step 7.
- 14 (the bound): holds by the same turn; nothing added.
- 17 (default `more`): unchanged, and becomes true for HTTP/2 only by this step.
- 3 and 4 (a true `flush`): not here, step 7. A handler's `flush` stays "the loop has it".
- 0294's items on rooms: a slice written with `more` no longer waits for a second buffer.
  0294's `next_packets()`: not here.

## What is built

1. **A held byte wakes the loop.** `write` that leaves bytes in an empty `pending_` calls
   `wake()`, as a post does. With rooms: a slice added to an empty list does. `wake()`
   cancels the loop's read, whose end is posted, never run inline: so the handlers that
   were ready before have had their turn. This is item 13's node without an executor,
   which http2 doesn't know.
2. **The loop takes what is held.** `take_posts` takes `pending_` of each stream whose
   `resp` is empty, without `posting`: the head first, then `pending_` becomes `resp`. The
   handler isn't woken, for it doesn't wait.
3. **The level.** The loop's write goes with `more` when something is left that may go
   now, else `write`. Left is: `next_stream()` is not 0, a stream whose `resp` this pass
   emptied has more posted or held, or a head, an answer or a control frame that found no
   room in the buffer. The write inside the receive loop is always `more`.
4. **`owes_`.** Set by a write with `more`, cleared by one with `write`. The loop writes
   when the buffer has bytes or `owes_` is set. With an empty buffer the level is always
   `write`, so the loop can't owe for ever. Every wait of the loop but the write itself
   (the read, a parked piece, room for a stream, the handlers' end) lies behind that
   place, or behind `finish()`, which does the same.

## Where a stream's bytes are

- N nothing held; H held in `pending_` (or the list), loop woken; P posted, handler waits;
  Q taken: in `resp`, `pending` set at the connection; W as Q with a window shut;
  R reset; E the handler ended.
- H and P can stand beside Q or W: one buffer on its way, one being filled, as today.

## States and events

| Event | N | H | P | Q | W |
|---|---|---|---|---|---|
| write `more`, fits | H, wakes | H, no wake (already) | can't be: the one writer waits | H beside Q, wakes; taken when `resp` is empty | H beside W, wakes once; nothing is taken |
| write `more`, buffer full | P, waits | P, waits | - | P beside Q | P beside W, for `write_timeout` at most, then reset (as today) |
| write `write` or `flush` | P | P, all held go | - | P | P as above |
| loop's turn | - | head if not sent, then Q | Q, handler woken | DATA; N when empty | nothing; doesn't count as left |
| no room in the loop's buffer | - | stays H; counts as left (`more`) | stays P; same | stays Q; same | - |
| window opens | - | - | - | - | Q; when empty, H or P behind it is taken in the next pass, for the DATA just written keeps the loop going |
| SETTINGS changes windows | - | - | - | W, or stays | Q, or stays |
| handler returns | the end is posted; END_STREAM | posted with the end: one frame, as today | can't be | end posted behind Q | same, for `write_timeout` |
| handler throws, head not gone | 500 | 500, held bytes dropped | - | can't be: Q has a head | - |
| handler throws, head gone | R | R, held dropped | - | R, `resp` dropped | R |
| the client resets | R, handler stopped | R; what it holds goes with the handler | R, the post is refused | R | R |
| abort(), refused memory | R (503 before the head) | same | same | R | R |
| server's stop | handler hears it; what is held or taken goes | same | the post fails, R (as today) | goes | goes, or `window_timeout` |
| connection's write fails | end: all handlers stopped, nothing sent | same | same | same | same |
| no frame or buffer for the loop | connection closed at once | same | same | same | same |

## Who waits for whom

| Waits | For | At most | Which event wakes, and can it still come |
|---|---|---|---|
| the loop's read | the client, or `wake()` | its own times | any H or P sets `woken`; a write that finds no read waiting is seen by `woken` before the next read |
| the loop's write | the layer below | `write_timeout` | TLS and TCP complete a `more` themselves (item 1) |
| a handler in a post | the loop's turn with `resp` empty | `write_timeout` | the loop's `took` |
| TLS's held bytes | the loop's next write | the loop's pass | `owes_`: before every other wait |

## What changes for a program

- **Head and length.** A handler that writes and then awaits has its head sent after that
  turn: without `Content-Length`, and a throw afterwards is a reset. Today the first 16
  KiB or so (one response buffer) wait, with a length and a 500, until it is full or the
  end. A handler that never suspends sees no change.
- **A body that fails (408, 413)** after the first turn of writes no longer has that
  status: the handler sees the failed read and ends its own response, as after a flush.
- **HEAD.** Such a handler's HEAD answers after the same turn, without a length, like its
  GET. Else a HEAD of an event stream that writes with the default would never be
  answered.
- **More frames when idle**, fewer waits: row a of the record.
- **The end** of an answer whose bytes have all gone is an empty DATA frame of 9 bytes.

## What I doubt, for the reader

1. A busy connection of 8 streams with 50 bytes each: a pass finds 472 bytes and is then
   dry by item 12, for a posted handler isn't bytes. So records hold a pass, not 16 KiB;
   only TCP's tails (step 3) join passes into full segments. The lead's text says "records
   and packets must be full". I expect that for 64 streams with larger pieces, not for 8
   of 50 bytes. It is measured before anything is promised.
2. `wake()` cancels a read each time. On io_uring that is one cancel and one new read for
   each turn that begins with an idle connection, as each flush costs today. Counted.
3. Is there a way that a stream is left with H while the loop sleeps? I found none: H
   beside W relies on the window's frame, H without room on the write that made the room.
4. `window_timeout` starts for bytes that a handler wrote with `more` and that were
   taken: a slow chat behind a shut window can now be reset, as with `flush` today.
5. A write with `more` that comes back failed while a handler's bytes are held.
6. Rooms: a slice into which a read still writes isn't in the list; a slice that is cut
   keeps its rest in `resp`. Does "wake when the list was empty" miss a list that is
   empty while `resp` holds such a rest?

## Tests, each with its fault planted

A held byte leaves after its turn without another act; of two streams in one pass, in one
write; H behind W goes when the window opens, by the stream's and by the connection's; H
with no room for the head; reset, stop, throw, abort, HEAD, trailers with H held; `more`
then `write` at the layer below over a scripted stream, never a wait while owing, and the
empty write when the bytes vanished (a reset during the write); random handlers over a
stream that refuses to be read while it is owed. The units table: paced and busy, 8
and 64.

## Counted already

None of the benchmark's shop rows stream: `benchmarks/` has no streaming handler, and
`web::routes` gives a page no response stream but for event routes, whose writer flushes
each event. So the shop's cost is the loop's own (`owes_`, the level): `insn.py`.
