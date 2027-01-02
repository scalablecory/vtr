# tcp tests

The evidence behind the Verification summary in `../README.md`. Mutation specifications
are in `mutations.json`.

## tcp_orphan_test

`tcp_orphan_test.cpp` reuses the wire provider in `tcp_test.hpp` for application-close
loss reporting, without adding cases to the existing tcp_test oracle files. Reset
segments are encoded, checksummed and delivered to the peer. Ordinary shutdown_write,
old duplicates, out-of-window data, ACK and FIN are controls for false resets.

## tcp_test

`tests/tcp_test_*.cpp`, one target; `tests/tcp_test.hpp` holds the harness and lists
which file holds which section. Two connections over a simulated wire with virtual time,
loss, reordering, targeted drops, wraparound, zero windows, aborts and timeouts; window
scale negotiation (both, one side) with a 600 kB transfer over 256 KiB windows; Nagle
with and without nodelay; delayed, every-second and quick ACKs; immediate duplicate
ACKs; the challenge ACK budget and unacceptable ACKs; urgent marks; keep-alive probing
and abort; a path MTU decrease mid-transfer and a path that silently drops large
segments.

The "peer:" cases play the peer segment by segment: for every exchange the connection
starts (active and passive open, data, its FIN first or second, keep-alive) a peer that
accepts, refuses, answers late, twice or never; the table above them names the case for
each. SYN flood eviction is tested at the stack level (`netstack_ipv4_test`).

`tcp_test_reordering.cpp` holds the cases of late segments (decision 0234): what a D-SACK
proves and what it does not, the reordering window's growth, bound and end, what is sent
while RACK waits, a peer that reports D-SACKs for ever, and a path that holds segments back.

`tcp_test_held.cpp` holds the cases of `write(data, true)` (decision 0293): what stays and
what lets it go, one at a time; behind a closed window, that nothing asks for what is held
while full segments are asked for; keep-alive meanwhile; that a ring of fewer than four
segments holds nothing, and a writer that filled one of four has room again a round trip
later; and a writer that promises more with nearly every write over a line that loses and
reorders, 300 seeds, with buffers and windows of less than a segment too.

`tcp_test_shut_window.cpp` (15 cases) holds the other direction of a connection while one
is shut: what number an ACK and a reset carry after a probe that is on its way, refused or
accepted, after a FIN that went as one and after a window that shrank; and what a shut
window takes one past its edge and what it doesn't. Its last case is the whole of it: 300
bytes each second come at their own pace for ten minutes beside an upload that nobody
reads.

`tcp_test_send_ring.cpp` (6 cases) holds a send ring whose memory is lent and given back:
without memory it has the room, copies small owned writes and holds a promised tail as
with it; it goes back with the last acknowledgment, other memory serves the next write, a
lent write doesn't hold it, a reset connection gives it back; and a write without it
panics.

`tcp_test_received.cpp` (19 cases) holds the buffers of what nobody has read, and the
window. 300 random runs of segments in any order, overlapping, beside and behind each
other, with reads in between, give the stream that was sent, never more buffers than the
window and two more hold, and none when nothing is unread. Single bytes are packed, one
byte in each buffer's stretch holds four buffers, and a waiting reader's bytes none. Each
end of a connection gives them back, and keeps what can still be read. The window grows to
over 1 MB for a reader that keeps up at 50 ms, and stays at 64 KiB for one that stops.
What is read is told in a segment of its own only when it adds one to the window, and not
at all while more lies unread than the window aimed at: after a quiet time, and for a slow
reader. A shut window opens by a segment or half of it, also when a probe asks. Windows
are told in steps of 1 KiB, and of 16 KiB for the largest window, and the edge never goes
back by a whole step. A pool without memory ends the program. 300 more random runs look,
gather, consume, take and read: a piece stays unchanged whatever comes, leases keep their
bytes, and every buffer goes back. A message of 50,000 bytes that is looked at after each
segment moves twelve times at most. What `most_unread` promises does come.

`tcp_test_packets.cpp` holds the cases of `packet.hpp`, `make_first_numbers` and
`limited_connection` (decision 0240): two connections that talk through whole packets of
either family, with data that lies in the buffer already and with a device's checksums, and
a visitor who sends a byte now and then, forever.

## tcp_upload_trial

Uploads in virtual time over a line that carries so many bits in a second, vtr's TCP at
both ends, a sender that is never the limit and a reader that reads at once: MB/s with a
largest window of 16 KiB and without a limit, and the most MB of receive buffers held at
once. Each run begins at 64 KiB and sends what the line carries in two seconds (in half a
second with 1 % lost), so the first round trips count: at 150 ms without a loss they are
the whole difference to the line's speed. With losses the sender's congestion window is
the limit (RFC 5681: some 1.22 segments in a round trip over the root of the loss, 1.2
MB/s at 150 ms and 0.01 %). Seed 7, 2027-01-01.

| Line | Round trip | Lost | 16 KiB | Follows | Held, most |
|---|---|---|---|---|---|
| 100 Mbit/s | 1 ms | 0.00 % | 11.79 | 11.85 | 0.00 |
| 100 Mbit/s | 1 ms | 0.01 % | 11.79 | 11.84 | 0.07 |
| 100 Mbit/s | 1 ms | 1.00 % | 6.06 | 8.08 | 0.05 |
| 100 Mbit/s | 20 ms | 0.00 % | 0.72 | 11.07 | 0.00 |
| 100 Mbit/s | 20 ms | 0.01 % | 0.72 | 8.68 | 0.48 |
| 100 Mbit/s | 20 ms | 1.00 % | 0.38 | 0.55 | 0.05 |
| 100 Mbit/s | 150 ms | 0.00 % | 0.10 | 6.09 | 0.00 |
| 100 Mbit/s | 150 ms | 0.01 % | 0.10 | 5.69 | 3.59 |
| 100 Mbit/s | 150 ms | 1.00 % | 0.07 | 0.09 | 0.06 |
| 1000 Mbit/s | 1 ms | 0.00 % | 14.29 | 118.30 | 0.00 |
| 1000 Mbit/s | 1 ms | 0.01 % | 14.19 | 107.00 | 0.23 |
| 1000 Mbit/s | 1 ms | 1.00 % | 7.64 | 10.32 | 0.05 |
| 1000 Mbit/s | 20 ms | 0.00 % | 0.72 | 104.40 | 0.00 |
| 1000 Mbit/s | 20 ms | 0.01 % | 0.72 | 8.42 | 2.22 |
| 1000 Mbit/s | 20 ms | 1.00 % | 0.47 | 0.55 | 0.05 |
| 1000 Mbit/s | 150 ms | 0.00 % | 0.10 | 48.93 | 0.00 |
| 1000 Mbit/s | 150 ms | 0.01 % | 0.10 | 1.77 | 8.58 |
| 1000 Mbit/s | 150 ms | 1.00 % | 0.07 | 0.08 | 0.06 |

## tcp_differential_netns

`tests/interoperability/tcp_differential.cpp` (at the repository root) sends the same segments to Linux's TCP
through a TAP device and to the native stack, and compares what each answers, normalized
(flags, sequence numbers relative to the initial ones, payload lengths, SYN options):
closed and listening ports, a repeated SYN, a stray ACK, in-order, out-of-order,
duplicate and out-of-window data, inexact and exact RSTs, a SYN and an ACK of unsent data
on an established connection, a segment without ACK, FINs, and the application's data
retransmitted until acknowledged. One difference is allowed: Linux delays its ACK of a
FIN so the application's close carries it, where this stack acknowledges the FIN at once
(both allowed, RFC 1122 4.2.3.2).
