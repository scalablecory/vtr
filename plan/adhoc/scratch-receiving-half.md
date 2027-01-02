# Scratch: the receiving half of the native TCP (decision 0297, step 2)

`tcp::received` (`detail/received.hpp`) takes the place of the receive ring: a list of
buffers from the stack's receive pool (`buffer_pool&` in `connection::reset`), each for the
numbers from its `start` on, one grid for all. It knows the bytes in order, and up to four
ranges behind gaps, each with its last buffer, so nothing walks the list but a segment
through its own bytes.

| State or event | Who holds receive buffers |
|---|---|
| SYN cookie, half-open, listener, quiet connection | nobody |
| Data in order, a reader waits, nothing stored | nobody: copied into the reader's memory |
| Data in order, nobody reads | the connection: as many as the bytes need, packed |
| Data behind a gap | the connection: the buffers of its numbers, shared with what lies beside |
| A fifth range | not stored with SACK; without it the farthest goes back first |
| The gap is filled | the ranges join by pointers, nothing is copied |
| Read | a buffer goes back when its last byte is read, the last one too, unless a range lies in it |
| The peer's FIN or reset | what is unread stays for the reader |
| abort, orphan with unread bytes | all go back at once |
| Orphan, TIME-WAIT | nobody: it began with nothing unread |
| Handle gone, slot released | all go back (`drop_received`) |
| Pool empty | the program ends (0295) |

The window is `io::receive_window`'s. What was read counts at the next `next_output(now)`,
which has the time. The edge moves only when a segment leaves (`make`).

Order: core and its tests; the stack; the users of `tcp_rx_buffer`; hello_web; documents;
the trial over the native TCP; the count over HTTP.
