# rio

Status: experimental (0.1.0). Windows only.

Names: target `vtr::rio`, include `<vtr/rio/...>`, namespace `vtr::rio`.

TCP streams and UDP sockets on Windows' Registered I/O (decision 0213): sends and receives
go through queues shared with Windows, from memory registered before. They are served by
the loop of an `iocp::port`, beside its other sockets. It is an option, not the default:
use it for a busy server with many small exchanges, or for UDP at a high rate
("Benchmarks").

- `engine`: the registered memory and the completion queue. Both grow with use.
- `tcp_stream`, `tcp6_stream` (`io::stream`, `io::abortable`): made from a connected
  `iocp::tcp_stream` whose socket was opened with `registered_io`.
- `udp_socket`, `udp6_socket` (`io::datagram_socket`): receives kept posted, requests
  handed over in batches, and `send_segments`, one send that arrives as many datagrams.

API: `vtr/rio/engine.hpp`, `vtr/rio/stream.hpp`, `vtr/rio/datagram.hpp`. Example:
`examples/rio_echo.cpp`.

**Tested over loopback only**, on one machine (Windows 11 build 26300). What it does on a
real network, the close below included, is assumed.

Untrusted input: none (a peer's bytes are passed on, not interpreted)
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/rio/engine.hpp`: `engine`, its options and counters.
- `include/vtr/rio/registered_pool.hpp`: `registered_memory`, the pool that grows over it,
  and `refusal`: what ran out.
- `include/vtr/rio/stream.hpp`: the TCP streams.
- `include/vtr/rio/datagram.hpp`: the UDP sockets, their limits and counters.
- `src/native.hpp`: Windows' functions, found when the first engine is made, and what the
  engine knows of a socket.
- `src/engine.cpp`: the queue, the port's hook and the closing connections.
- `src/registered_pool.cpp`: registering memory, and the pool's growth.
- `src/stream.cpp`, `src/datagram.cpp`: the sockets' operations.

## Ownership, cancellation, allocation

The port outlives the engine, and the engine its sockets (it panics otherwise). One thread
uses all of them. **The engine's destructor blocks** until Windows has completed every
request; it resets the closing connections, so it does not wait for a peer.

Windows cannot take a single request back. A canceled read ends, and its receive stays for
the next read. A canceled write that was copied goes on without its caller: it succeeds
when all of it had been handed over, else it ends `canceled` and later writes end
`connection_aborted`. One sent from the engine's own buffers is ended by a reset. A
canceled UDP send still goes out. Decision 0213 lists each promise with its test.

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

- **Buffers.** A read that brings data takes one, and so does each copied piece of a write.
  The leases that readers keep come from the same pool. When none is free, the engine
  registers as much memory again as it has, from 64 KiB to 64 MiB at a time, and less
  where that much is refused. It gives nothing back before its end.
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

**Locked memory.** Windows keeps registered memory in RAM: the engine's buffers, the slots,
64 bytes for an engine with streams, and for each UDP socket
`receives * (receive_size + 64) + sends * (send_size + 128)`, each size rounded up to 64
bytes. `locked_bytes()` says it for all of them.

## Known hazards

- **A closed connection holds its place until the peer closes**, for `close_wait` at most.
- **A completed write is not a delivery** ("Closing").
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

- `rio_contract_test` (20 cases): the stream and datagram contracts of `vtr/io/testing/`,
  over IPv4 and IPv6, unchanged.
- `rio_stream_test` (20 cases): the closes, what a cancel does, and the limits.
- `rio_slot_test` (12 cases): when a stream waits in its slot and when with a buffer, a
  message longer than the slot, no buffer when data arrives, and the slots' memory.
- `rio_growth_test` (9 cases): growth of the buffers and the queue, and what a refusal
  says; Windows' refusals **by injection only**.
- `rio_datagram_test` (16 cases): bursts up to and past the depth, batches, segments,
  refusals.
- `rio_failure_test` (6 cases): **by injection only**, a call that Windows refuses.
- **Not tested**: a real network, loss on the way, hops that ran out, a multicast
  datagram's destination address, and a Windows without Registered I/O.

## Benchmarks

2026-12-22 on a Ryzen 9 5950X (32 threads) with Windows 11 build 26300 and the "High
performance" power plan. **Loopback only**, both ends in one program. WSL shares the CPU
with Windows; its load was at most 0.26, and Windows' CPU use before each run at most
5.9%. Medians of 5 runs, range in brackets. They were taken with an engine whose memory
was fixed at the start; what growth costs is not measured.

`rio_bench`, nanoseconds each. One of the five runs was about twice as slow in several
rows, which is the upper end of their ranges:

| | `iocp` | `rio` |
|---|---|---|
| TCP exchange of 64 bytes, 1 connection | 19,498 (19,018-32,254) | 15,175 (15,057-31,807) |
| TCP exchange of 64 bytes, 64 connections | 19,137 (18,766-35,544) | 16,952 (16,891-29,166) |
| TCP bulk, per 64 KiB | 17,353 (17,210-24,497) | 17,080 (16,963-17,303) |
| UDP datagram of 1,200 bytes, bursts of 32 | 9,542 (9,464-9,777) | 5,728 (5,684-5,764) |
| the same, each burst one segmented send | | 2,916 (2,684-3,160) |

So small TCP exchanges save 22% on one connection and 11% on 64, and **bulk TCP that starts
on a new connection saves next to nothing (2%)**. Bulk after a first transfer that the peer
had read to its end is faster: 14,700 against 17,800 ns, 17% less, in a run on 2026-12-23
that was not quiet (load 1.8). Without that first transfer most connections stay at the slower
rate for as long as they were measured, 32,000 transfers. The same requests go to Windows in
the same order in both cases, so the difference is Windows' own; whether a real network shows
it is not known.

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
