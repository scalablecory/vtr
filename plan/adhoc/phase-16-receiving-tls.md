# TLS receives by wait, look and consume

Decision 0297's step 4, the first half. `tls::stream` gives the contract
(`vtr/io/receive_stream.hpp`) over a transport that gives it. Over one that only has
`read(lease)` nothing changes until `net`'s streams are converted with HTTP/1.1; then that
way goes, with `stream_buffers::in`, `input_owner` and the large `in` of `resting_pages`.

## Who holds what

- **Below** (B): the transport's pieces. TLS takes from it only inside a wait, one record
  at a time, so what nobody asked for stays there and the transport's window bounds it.
- **Direct** (D): a record that lay whole in one piece, taken as a lease and opened there.
  Only when TLS holds no unread text: two records never hold two of the transport's
  buffers.
- **Own** (O): one block of the default pool. Unread text, then the part of the record
  that has come. A record is opened there and its text moved up to the text before it, so
  small records lie packed. The block grows with what has come: a header that promises
  16 KiB buys nothing, a quarter of the record buys the room for the rest.
- While a wait is suspended D is empty and O is no more than some four times what lies in
  it, or gone. One exception: a wait for room in `out`, amid a whole record that the
  connection has not finished. That record stays where it lies, also in D, until the
  transport takes our output.

## The ends

| Event | No text, no part | Text unread | Part of a record in O |
|---|---|---|---|
| close_notify | `ended` | `data` while more than `beyond`, then `ended` | not possible: it is a record, which is whole |
| the transport's end without it | throws connection_reset, for good | the same after the text, which stays in `data()` | the same; the part is never shown |
| an alert, ours or the peer's | throws its kind, for good | the same; the text stays | a tag that is wrong: the same, and nothing of that record is shown |
| a key update | answered by the pump; the wait goes on | the same | a record by itself |
| a reset | the transport's throw, asked again each time | the same; the text stays | the same |
| the token | `canceled`; what comes later is the next wait's | the same | the part stays in O for the next wait |
| the wait destroyed | the transport's wait goes with it; nothing was lent to the system | the same | the same |
| `close()`, `abort()` | waits throw closed | `data()` is empty from there on | O goes back, wiped |
| `close()` with bytes below that nobody asked for (a close_notify, what follows a refused header) | they are dropped, so TCP ends with a FIN and our alert arrives; what comes later resets, as it did | the same | the same |
| the stream gone, a lease of `take()` out | - | the lease counts on D or O, which is wiped and goes back with the last of them | - |
| the transport takes nothing of our answers (`out` full) | the wait reads on below until there is room; a cancel ends only the wait | the same | the same; what is below may pile up to its window, then a cancel ends the output, as for `read` |

D and O go back as soon as the last text is consumed and no part of a record is there,
not only with the next wait. A whole record that the connection has not finished (it asks
for the same one again while `out` has no room) is not moved.

Who frees O: `settle()` (a wait that suspends), `room()` (a larger block, or what lay in
it moves), `clear()` (`close()`, `abort()`, the destructor), and the last lease. Who frees
D: a `consume()` or `take()` that empties it, `leave_piece()` (a wait for more than it
has), `dropped()` (a record with no text), `clear()`, and the last lease. All of them run
on the reader's side and in its calls, but `close()` and `abort()`: these may come while a
wait is suspended in the transport, which has no memory of ours then, and the wait looks
at `closed_` first when it goes on.

## What a peer may buy for free

| It sends | It holds here | One packet of 1,460 bytes buys |
|---|---|---|
| a header and a byte, then nothing | a block of 64 bytes | one wait |
| a quarter of a record of 16 KiB, then nothing | a block for the whole record, 16.7 KB, from 4,162 bytes on | a copy of 1,460 bytes, and at most one more of what lay there for each doubling |
| records of one byte | its bytes, packed: 23 on the wire for one | 63 openings |
| empty records | nothing; the connection ends after `max_idle_records` | 66 openings |
| requests that nobody reads | nothing here: they stay below, in the transport's window | nothing |
| key updates, and doesn't read | one answer for all between two writes | 54 openings |

Text that the reader doesn't consume ends at `most_unread`, then `full`. A wait that joins
moves the unread text when the block has no room behind it: at most what was consumed
before it, or into a block half as large again, so each byte is moved a few times at most.
