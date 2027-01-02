# rio

Status: experimental (0.1.0). Windows only.

Names: target `vtr::rio`, include `<vtr/rio/...>`, namespace `vtr::rio`.

TCP streams and UDP sockets on Windows' Registered I/O (decision 0213): sends and receives
go through queues shared with Windows, from memory registered before. They are served by
the loop of an `iocp::port`, beside its other sockets. It is an option, not the default:
use it for a busy server with many small exchanges, or for UDP at a high rate
("Benchmarks"). [USAGE.md](USAGE.md) shows it in use.

- `engine`: the registered memory and the completion queue. Both grow with use.
- `tcp_stream`, `tcp6_stream` (`io::stream`, `io::abortable`): made from a connected
  `iocp::tcp_stream` whose socket was opened with `registered_io`.
- `tcp_receive_stream`, `tcp6_receive_stream` (`io::receive_stream`, decision 0297): the
  same, received by wait, look and consume. One that waits has 256 bytes with Windows.
- `udp_socket`, `udp6_socket` (`io::datagram_socket`): receives kept posted, requests
  handed over in batches, and `send_segments`, one send that arrives as many datagrams.

API: `vtr/rio/engine.hpp`, `vtr/rio/stream.hpp`, `vtr/rio/receive.hpp`,
`vtr/rio/datagram.hpp`. Example: `examples/rio_echo.cpp`.

**Tested over loopback only**, on one machine (Windows 11 build 26300). What it does on a
real network, the close below included, is assumed.

Untrusted input: none (a peer's bytes are passed on, not interpreted)
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/rio/engine.hpp`: `engine`, its options and counters.
- `include/vtr/rio/registered_pool.hpp`: `registered_memory`, the pool that grows over it,
  and `refusal`: what ran out.
- `include/vtr/rio/stream.hpp`: the TCP streams.
- `include/vtr/rio/receive.hpp`, `src/receive.cpp`: the TCP streams that receive by wait,
  look and consume, linked only where used.
- `src/stream_state.hpp`: what both kinds of stream keep, and the writing half they share.
- `include/vtr/rio/datagram.hpp`: the UDP sockets, their limits and counters.
- `src/native.hpp`: Windows' functions, found when the first engine is made, and what the
  engine knows of a socket.
- `src/engine.cpp`: the queue, the port's hook and the closing connections.
- `src/registered_pool.cpp`: registering memory, and the pool's growth.
- `src/stream.cpp`, `src/datagram.cpp`: the sockets' operations. Each has a `commit()`, which
  hands Windows the requests that it queued.

## Ownership, cancellation, allocation

The port outlives the engine, and the engine its sockets (it panics otherwise). One thread
uses all of them. **The engine's destructor blocks** until Windows has completed every
request; it resets the closing connections, so it does not wait for a peer.

Windows cannot take a single request back. A canceled read ends, and its receive stays for
the next read. A canceled write that was copied goes on without its caller: it succeeds
when all of it had been handed over, else it ends `canceled` and later writes end
`connection_aborted`. One sent from the engine's own buffers is ended by a reset. A
canceled UDP send still goes out. Decision 0213 lists each promise with its test.

A `tcp_receive_stream` keeps each slot and buffer that it received into until the last
byte is consumed and the last lease of `take()` is gone; the engine outlives these leases.
It has memory with Windows only while somebody waits, or where such a wait was canceled:
what then comes is the next wait's.

Each socket takes a state from the heap when it is made, and a UDP socket its registered
memory, which goes back when the socket is closed and Windows has ended its requests. The
operations are awaiters with no frame. They allocate nothing, except that a read or a
write that finds no free buffer registers more ("Limits and frames"). The engine keeps its
buffers until it is destroyed.

### Closing

Windows resets the connection of a registered socket that is closed before the peer has
closed its side. A peer on Registered I/O then loses what it has not read. So `close()`:

- with every write complete, sends the end of the stream and keeps the socket until the
  peer's end arrives. Then the close is clean;
- with a write pending, or with received bytes unread, resets the connection at once.

Three things cut the wait short, each with **a reset, and with it any bytes that the peer
has not read**: `close_wait` runs out; a new socket would be refused, by the limit of
connections or because Windows has no memory for its queue, and the connection that has
been closing longest gives up its place; the engine is destroyed.

**A completed write is not a delivery.** It means that Windows is done with the bytes.
They may still be on the way, or in the peer's system and unread, when a reset discards
them. A program that has to know that its peer got them needs an answer from the peer.

`close()` returns nothing, so `engine::stats()` counts how the closes ended:
`closed_clean`, `closed_by_peer` (a reset by the peer, or data nobody reads),
`closed_expired` and `closed_evicted`.

### Errors

Exhaustion is `no_buffer_space`, a value or the code of an `out_of_space`, and is answered
at once. `engine::last_refusal()` then says what ran out, with Windows' error: the limit
of connections or of registered memory, the system's memory, a registration, the
completion queue or a socket's request queue. `describe()` names it for a log line.

- `engine`'s constructor throws `invalid_argument` (a `close_wait` of 0, buffers of 4 GiB;
  `unsupported` without Registered I/O), `out_of_space`, `io_failure` and
  `std::bad_alloc`.
- `adopt` throws `invalid_argument` (a socket not opened for it, options out of range, an
  engine without buffers), `state_conflict` (`closed`), `connection_failure` and
  `std::bad_alloc`. Value: `no_buffer_space`. The connection stays with its owner in each
  case.
- A stream's `read` and `write` throw and return what `vtr/io/stream.hpp` says;
  `no_buffer_space` is a value of both, and after it the stream is usable, unless a part
  of the write was sent.
- A `tcp_receive_stream`'s `adopt` also throws `invalid_argument` for a slot of 0 bytes or
  as large as a buffer and for a `most_unread` of 0 or over 1 GiB, and returns
  `no_buffer_space` when `locked_bytes` leaves no slot for it. Its `wait` returns and
  throws what `vtr/io/receive_stream.hpp` says.
- `udp_socket::bind` throws what `iocp::udp_socket::bind` does, `invalid_argument` for a
  limit of 0, `out_of_space`, and `std::bad_alloc`.
- `receive_from`, `send_to` and `send_segments` throw `invalid_argument`
  (`message_too_long`; a segment of 0), `state_conflict` (`closed`) and `io_failure`.
  Values are the datagram contract's: on a socket bound with `report_unreachable`, a
  peer's port unreachable is `connection_refused`. Hops that ran out are
  `host_unreachable` on any socket, since Windows has no option for them here. Each such
  answer costs one receive, which is posted again.

Leases go back during unwinding, and a UDP socket stays usable after a throw.

## Limits and frames

An engine has two limits, set when it is made, and none by default:

- `engine_options::connections`: its streams, those that are closing included.
- `engine_options::locked_bytes`: its registered memory, that of the UDP sockets included.

Without them it grows until Windows or the system refuses:

- **Buffers.** A read that brings data takes one, and so does each copied piece of a
  write. The leases that readers keep come from the same pool. When none is free, the
  engine registers as much memory again as it has, from 64 KiB to 2 MiB at a time, and
  less where that much is refused. 2 MiB hold the loop for about 0.07 ms ("Benchmarks").
  It gives nothing back before its end.
- **Slots.** Each stream has `stream_options::slot_bytes` of registered memory (1,024 by
  default) for its life, and waits for data there: an idle connection holds no buffer.
  They grow in the same way, in a pool of their own for each size. 0, or as much as a
  buffer, gives a stream none.
- **The completion queue** has room for each request that the sockets may have under way:
  1 plus its `stream_options::sends` for a stream, `receives` plus `sends` for a UDP
  socket. It doubles when a socket is made that does not fit. Windows' own maximum is
  134,217,728.

What a composition chooses, with no default: `buffer_size` (0 for an engine without
streams), `close_wait` ("Closing", above), and the `datagram_limits` of each UDP socket. A
stream has at most four sends under way.

**`datagram_limits::receives` is the socket's whole receive buffer**, in datagrams. It
must cover what arrives between two turns of the port's loop, and what the consumer leaves
waiting. A consumer that keeps leases takes nothing from it: each datagram is copied into
the caller's lease, and its receive is posted again at the next pass. "Benchmarks" has the
loss by depth.

**When a stream waits with a buffer.** What arrives in the slot is copied into a buffer.
Bytes that fill the slot are more than it holds, so the reads after that receive straight
into buffers. The stream goes back to its slot after a receive that the slot would have
held, and at a write that follows a receive which did not fill its buffer: an answer to all
that came.

**What a `tcp_receive_stream` holds.** While it waits, one slot of
`receive_options::slot_bytes` (256 by default, 320 with the piece's head); while it
doesn't, nothing but what its reader left. A request that fits is read in the slot. After
a receive that filled the slot the next goes into a buffer, which a peer then holds who is
silent after just so much. Once half of `engine_options::locked_bytes` is registered, it
does so only when Windows has more already (`SIO_TCP_INFO`, some 4 µs, asked once for what
is there at a time), and else into a slot. A part that waits for its rest lies in a block
of pages, 4 KiB for most. What lies here is at most `beyond` bytes and one receive more,
and never more than `most_unread` (1 MiB by default).

**`locked_bytes` with such streams**: 320 bytes for each of `connections`, 64 for the
engine, and the rest is buffers, for uploads and for what is written. A connection whose
slot it does not hold is refused. Without a limit of `connections` the slots may take all
of it, and writes then end `no_buffer_space`.

**Locked memory.** Windows keeps registered memory in RAM: the engine's buffers, the slots,
64 bytes for an engine with streams, and for each UDP socket
`receives * (receive_size + 64) + sends * (send_size + 128)`, each size rounded up to 64
bytes. `locked_bytes()` says it for all of them.

## Known hazards

- **A closed connection holds its place until the peer closes**, for `close_wait` at most.
- **A completed write is not a delivery** ("Closing").
- **A reset takes unread bytes with it**: Windows drops what came before a peer's reset
  and lies in no receive yet.
- **Leases of `take()` can leave a `tcp_receive_stream` without memory to hear its peer.**
  Each lease holds its whole slot or buffer. With a limit of `locked_bytes` and all of it
  in leases, a wait stands in a line until one goes back, and hears neither an end nor a
  reset. Copy what you keep for long.
- **A datagram without a posted receive is lost, and nobody counts it.** Windows reports
  no such drop, and `SO_RCVBUF` does not help. `datagram_stats::dry` counts the times that
  every receive was used up, when drops were possible.
- **A waiting read may hold a buffer** on a connection that has gone idle: after much data
  with no answer, after a last receive that exactly filled the slot or its buffer, or where
  the next read was issued before the answer. Windows cannot take that receive back, so it
  lasts until the peer sends again or the stream closes. With `slot_bytes` 0 every waiting
  read holds one.
- **A read may end `no_buffer_space` when its data arrives**, not only when it is issued.
  The bytes stay in the slot for the next read.
- **Registered memory is not given back** before the engine's end, and Windows cannot page
  it out. Without `engine_options::locked_bytes`, a peak of use takes as much RAM for
  good.

## Not supported

- Receiving several datagrams coalesced into one buffer: Windows accepts the option on
  such a socket. Whether it applies it is not known: over loopback it coalesces for no
  socket.
- Sockets of an ordinary listener or `connect`: open them with `registered_io`.
- Waiting for data with no registered memory at all: Windows fails a receive of zero bytes.

## Verification

All run on Windows over loopback (decision 0210 item 5), in the `windows-clang` preset.
Mutations: `tests/mutations.json`; those of the port's hook are in iocp's.

- `rio_contract_test` (21 cases): the stream and datagram contracts of `vtr/io/testing/`,
  over IPv4 and IPv6, unchanged.
- `rio_stream_test` (21 cases): the closes, a reset that a write hears first, what a
  cancel does, and the limits.
- `rio_receive_test` (25 cases): the receive contract over IPv4, IPv6 and little memory;
  which memory lies with Windows and when, one slot after any number of bytes, a small
  request by one receive; the slot that each connection is promised; the line, each way
  out of it, and random readers who share little; every end against the receive that
  Windows has.
- `rio_batch_test` (11 cases): a stream's sends go in batches and none is left behind; a
  flush goes before it returns, with its stream's writes before it; one of no bytes sends
  nothing itself and ends, behind what waits before it; a commit that Windows refuses
  (**by injection only**).
- `rio_slot_test` (12 cases): when a stream waits in its slot and when with a buffer, a
  message longer than the slot, no buffer when data arrives, and the slots' memory.
- `rio_growth_test` (10 cases): growth of the buffers and the queue, and what a refusal
  says; Windows' refusals **by injection only**.
- `rio_datagram_test` (17 cases): bursts up to and past the depth, batches, segments,
  refusals, and a datagram's addresses, multicast on the loopback interface included.
- `rio_failure_test` (8 cases): **by injection only**, a call that Windows refuses, and a
  Windows without Registered I/O.
- **Not tested**: a real network, loss on the way, hops that ran out.

## Benchmarks

On a Ryzen 9 5950X (32 threads) with Windows 11 build 26300 and the "High performance" power
plan. **Loopback only**, both ends in one program. WSL shares the CPU with Windows. Medians
of 5 runs, range in brackets.

**Sends in batches.** `rio_bench` on `rio`, nanoseconds each, with every send handed to
Windows by itself and with one commit a pass; up to four pieces under way in the first four
rows, two in the others. 2026-12-23, five rounds of the two in turn, each figure the median
of the five rounds: load at most 0.84, at most 922 connections in TIME_WAIT.

| | each send by itself | one commit a pass | |
|---|---|---|---|
| 64 bytes, 1 write outstanding | 7,351 (7,236-7,383) | 7,397 (7,315-7,517) | not shown |
| 64 bytes, 16 outstanding | 7,483 (7,362-7,500) | 6,949 (6,897-7,025) | -7% |
| 64 KiB, 1 outstanding | 16,872 (16,748-17,284) | 14,074 (14,035-14,331) | -17% |
| 64 KiB, 16 outstanding | 15,944 (15,690-16,083) | 15,769 (15,724-15,854) | not shown |
| exchange of 64 bytes, 1 connection | 15,489 (15,440-15,646) | 14,857 (14,762-14,941) | -4% |
| exchange of 64 bytes, 64 connections | 17,152 (17,015-17,264) | 16,228 (16,102-16,353) | -5% |
| bulk, per 64 KiB | 16,940 (16,877-16,947) | 14,105 (13,964-14,192) | -17% |
| bulk after 20 exchanges, per 64 KiB | 17,335 (17,011-17,381) | 14,138 (13,972-14,258) | -18% |
| bulk after a first transfer, per 64 KiB | 16,987 (16,896-17,135) | 14,070 (13,856-14,164) | -17% |

The 17% is probably not the saved calls alone: both ends share a loop here, and a send that
waits for the pass's end may find the reader's receive posted, which is faster (below). A
peer on another machine would not give that. Which it is was not measured.

**Against `iocp`**, nanoseconds each, 2026-12-23, before sends went in batches: WSL's load
at most 0.58, Windows' CPU use before each run at most 4.8%. The runs before had left up to
7,345 connections in TIME_WAIT, more with each round:

| | `iocp` | `rio` | `rio`, `slot_bytes` 0 |
|---|---|---|---|
| exchange of 64 bytes, 1 connection | 19,282 (19,189-24,135) | 15,466 (15,427-19,024) | 15,465 (15,348-19,152) |
| exchange of 64 bytes, 64 connections | 19,361 (19,207-27,606) | 17,304 (16,933-21,139) | 17,330 (16,876-23,469) |
| bulk, per 64 KiB | 18,156 (17,588-22,226) | 17,674 (17,116-21,285) | 17,992 (17,453-21,110) |
| bulk after 20 exchanges, per 64 KiB | 18,224 (17,305-18,614) | 17,681 (17,175-18,180) | 17,787 (17,177-18,463) |
| bulk after a first transfer, per 64 KiB | 18,252 (17,528-21,455) | 17,306 (16,996-21,020) | 14,477 (14,281-18,925) |

So, with each TCP send by itself, small exchanges save 20% on one connection and 11% on 64,
and **bulk TCP saves next to nothing (3%)**; the two have not been compared since. The slot
cost nothing in all rows but the last, where it cost 20%.
There Windows is faster because a receive was posted before the bytes came. A stream that
waits in its slot posts the buffer after them, and one without a slot is as slow when its
bytes come first. With the sender on a thread of its own the slot cost 1% (24,985 against
24,701, by a probe). Whether a real network shows any of this is not known.

**By wait, look and consume** (`tcp_receive_stream`), instructions of the whole program,
Windows' own among them, for an exchange of 64 bytes on one connection: two sends and two
receives. `rio_bench`'s rows by hardware counters (`uprof.py --counters core`), 200,000
exchanges, 2027-01-02, median of 3, spread in brackets. And what a connection holds that
sent five bytes and is quiet since: bytes of the process resident, 1,000 connections,
buffers of 4 KiB, one run:

| | a read that waits | `wait` | |
|---|---|---|---|
| `iocp`, instructions | 115,900 (1.9%) | 114,500 (2.1%) | within the spread |
| `rio`, instructions | 97,080 (0.1%) | 97,880 (0.0%) | +0.8% |
| `iocp`, a quiet connection | 5,480 | 1,634 | |
| `rio`, a quiet connection | 3,256 | 2,699 | |

`iocp`'s `wait` makes one call to Windows more for each receive. An upload by `wait` on
`rio` takes 19.1 us for 64 KiB, and 22.8 when Windows is asked each time what it has, as
it is once half of `locked_bytes` is registered: the medians of seven runs by turns of
`rio_bench` ("rio, by wait: TCP bulk"), with other work on the computer.

**UDP: a datagram sent and received on one thread**, nanoseconds. `rio_bench`, 1,200 bytes
in bursts of 32, 2026-12-24, five rounds of the rows in turn, each figure the median of
the five. WSL's load at most 0.98, Windows' CPU use at most 5%, at most 1 connection in
TIME_WAIT. The blocking calls receive a burst after all of it was sent, so they never
wait; `iocp` has 32 receives waiting, its dear case (below):

| | blocking calls | `iocp` | `rio` |
|---|---|---|---|
| each datagram a send | 5,326 (5,235-6,483) | 9,337 (9,177-10,005) | 5,642 (5,630-6,257) |
| each burst one segmented send | 2,830 (2,798-3,677) | | 2,465 (2,450-2,731) |

**UDP: what a server's thread costs.** `rio_server_bench`: cycles of the server's thread
for each datagram (`QueryThreadCycleTime`), while another thread sends bursts of 32 at an
even rate. The same day, load at most 0.98, median of five runs; no datagram was lost.
`rio` has 512 receives posted, the others a socket buffer of 4 MiB:

| | receives, 20,000/s | 100,000/s | receives and answers, 20,000/s | 100,000/s |
|---|---|---|---|---|
| blocking calls | 2,809 (2,756-3,858) | 2,717 (2,693-2,754) | 22,786 (22,450-25,234) | 21,070 (20,935-22,424) |
| `iocp`, 1 coroutine | 3,176 (3,013-3,522) | 2,936 (2,915-2,977) | 23,386 (23,146-25,945) | 21,807 (21,411-21,998) |
| `iocp`, 32 coroutines | 7,930 (7,827-8,338) | 6,812 (6,719-7,525) | 27,687 (27,309-30,639) | 25,679 (25,559-25,835) |
| `rio`, 1 coroutine | 762 (748-926) | 694 (651-742) | 21,253 (21,062-23,957) | 19,739 (19,670-19,993) |
| `rio`, 32 coroutines | 818 (759-993) | 723 (692-794) | 20,226 (20,162-22,434) | 19,559 (19,450-19,631) |

So `rio` takes a quarter of the cycles to receive, and 7% fewer than blocking calls to
receive and answer. Sending from 32 coroutines, whose sends go to Windows together, saves
1% to 5% against one that waits for each. Waiting receives cost `iocp` more than twice as
much, and the sender too (12,501 cycles for a datagram at 100,000 a second against 8,284);
`rio`'s 512 do not (7,809). Loopback delivers a datagram inside the send, so a send looks
dear here. A real network card, with its driver, its interrupts and perhaps segmentation
of its own, was not measured.

**Memory.** 1,000 idle connections with buffers of 16 KiB, a read waiting on each, register
1 MiB with the slot and 16 MiB without. For 10,000 the pool alone registers 16 and 192 MiB.

**What depth covers a burst.** Datagrams of 1,200 bytes in segmented sends of 32, so that
they arrive 32 at a time, received through this API's raw calls by a probe and not by
`udp_socket`. Loss in percent, and the receiver's CPU cycles for each datagram that
arrived, at 200,000 datagrams a second:

| Receives posted | Loss, Registered I/O | Cycles | Loss, ordinary socket with a 4 MiB buffer | Cycles |
|---|---|---|---|---|
| 1 | 96.95 (96.89-97.35) | 7,062 | 0.00 (0.00-0.00) | 2,082 |
| 8 | 75.52 (75.21-77.57) | 935 | 0.00 (0.00-0.00) | 4,111 |
| 32 | 2.65 (0.60-9.55) | 283 | 0.00 (0.00-0.00) | 5,982 |
| 128 | 1.15 (0.00-8.30) | 278 | 0.00 (0.00-0.00) | 6,094 |
| 512 | 0.00 (0.00-5.50) | 278 | 0.00 (0.00-0.00) | 6,165 |

A depth below the burst loses most of it. A depth of 512 covers these bursts in the median
run, and not in every run. **An ordinary socket with a 4 MiB buffer lost nothing at any
depth**, at this rate or with the sender flat out: where a lost datagram matters more than
the cycles, use `iocp::udp_socket`.

**What growth costs.** `rio_growth_bench`, microseconds for the one take that registers a
new region, on the loop's thread, 2026-12-23. WSL's load at most 0.51, Windows' CPU use
0.7%. Each run takes the median of 100 regions or more; the table has the median of 5
runs. A take that finds a buffer costs less than the clock shows (0.1).

| New region | Time | Per MiB |
|---|---|---|
| 64 KiB | 4.0 (3.9-4.2) | 64 |
| 256 KiB | 8.9 (8.8-9.4) | 36 |
| 1 MiB | 30.6 (30.5-31.2) | 31 |
| 2 MiB, the largest | 71.6 (71.3-71.9) | 36 |
| 4 MiB, before the limit | 253.9 (253.1-254.9) | 63 |
| 64 MiB, before the limit | 4,149.5 (4,068.8-4,182.4) | 65 |

The longest take of 2 MiB was 4.6 ms, in one run, and why is not known; in the other four
it was 0.19 ms at most. A step of 1 MiB would hold the loop for less, but takes a chunk of
the page heap to itself: 64 MiB in such steps committed 126 MiB, in steps of 2 MiB 64 (a
probe). More regions cost next to nothing (the same probe, once, not on a quiet machine):
Windows took 65,536 registrations of 4 KiB at a steady 1.3 us, and finding a buffer's
region takes 26 ns among 512 (1 GiB of buffers) and 9.5 ns among 22, where an exchange
takes 15,000.
