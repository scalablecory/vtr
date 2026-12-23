# rio

Status: experimental (0.1.0). Windows only.

Names: target `vtr::rio`, include `<vtr/rio/...>`, namespace `vtr::rio`.

TCP streams and UDP sockets on Windows' Registered I/O (decision 0213): sends and receives go
through queues shared with Windows, from memory registered once. They are served by the loop
of an `iocp::port`, beside its other sockets.

- `engine`: the registered memory and the completion queue, with the bounds of both.
- `tcp_stream`, `tcp6_stream` (`io::stream`, `io::abortable`): made from a connected
  `iocp::tcp_stream` whose socket was opened with `registered_io`.
- `udp_socket`, `udp6_socket` (`io::datagram_socket`): receives kept posted, requests handed
  over in batches, and `send_segments`, one send that arrives as many datagrams.

API: `vtr/rio/engine.hpp`, `vtr/rio/stream.hpp`, `vtr/rio/datagram.hpp`. Example:
`examples/rio_echo.cpp`.

**Tested over loopback only**, on one machine (Windows 11 build 26300). What it does on a
real network, the close below included, is assumed.

Untrusted input: none (a peer's bytes are passed on, not interpreted)
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/rio/engine.hpp`: `engine`, its limits and counters, `registered_memory`.
- `include/vtr/rio/stream.hpp`: the TCP streams.
- `include/vtr/rio/datagram.hpp`: the UDP sockets, their limits and counters.
- `src/native.hpp`: Windows' functions, found when the first engine is made, and what the
  engine knows of a socket.
- `src/engine.cpp`: the memory, the queue, the port's hook and the closing connections.
- `src/stream.cpp`, `src/datagram.cpp`: the sockets' operations.

## Ownership, cancellation, allocation

The port outlives the engine, and the engine its sockets (it panics otherwise). One thread uses
all of them. **The engine's destructor blocks** until Windows has completed every request; it
resets the closing connections, so it does not wait for a peer.

Windows cannot take a single request back. A canceled read ends, and its receive stays for the
next read. A canceled write that was copied goes on without its caller: it succeeds when all of
it had been handed over, else it ends `canceled` and later writes end `connection_aborted`. One
sent from the engine's own buffers is ended by a reset. A canceled UDP send still goes out.
Decision 0213 lists each promise with its test.

An engine and each UDP socket take their pages when they are made, and each socket a state
from the heap. The operations allocate nothing and are awaiters with no frame.

### Closing

Windows resets the connection of a registered socket that is closed before the peer has
closed its side. A peer on Registered I/O then loses what it has not read. So `close()`:

- with every write complete, sends the end of the stream and keeps the socket until the peer's
  end arrives. Then the close is clean;
- with a write pending, or with received bytes unread, resets the connection at once.

Three things cut the wait short, each with **a reset, and with it any bytes that the peer has
not read**: `close_wait` runs out; a new socket finds no share of the requests free, and the
connection that has been closing longest gives up its place; the engine is destroyed.

**A completed write is not a delivery.** It means that Windows is done with the bytes. They may
still be on the way, or in the peer's system and unread, when a reset discards them. A program
that has to know that its peer got them needs an answer from the peer.

`close()` returns nothing, so `engine::stats()` counts how the closes ended: `closed_clean`,
`closed_by_peer` (a reset by the peer, or data nobody reads), `closed_expired` and
`closed_evicted`.

### Errors

- `engine`'s constructor throws `invalid_argument` (a limit of 0, more than 4 GiB;
  `unsupported` without Registered I/O), `out_of_space`, `io_failure` and `std::bad_alloc`.
- `adopt` throws `invalid_argument` (a socket not opened for it, options out of range),
  `state_conflict` (`closed`), `connection_failure` and `std::bad_alloc`. Value:
  `no_buffer_space` when open sockets hold every share. The connection stays with its owner in
  each case.
- A stream's `read` and `write` throw and return what `vtr/io/stream.hpp` says; `no_buffer_space`
  is a value of both, and after it the stream is usable, unless a part of the write was sent.
- `udp_socket::bind` throws what `iocp::udp_socket::bind` does, `invalid_argument` for a limit of
  0, and `out_of_space` when no share is left.
- `receive_from`, `send_to` and `send_segments` throw `invalid_argument` (`message_too_long`; a
  segment of 0), `state_conflict` (`closed`) and `io_failure`. Values are the datagram contract's:
  on a socket bound with `report_unreachable`, a peer's port unreachable is `connection_refused`.
  Hops that ran out are `host_unreachable` on any socket, since Windows has no option for them
  here. Each such answer costs one receive, which is posted again.

Leases go back during unwinding, and a UDP socket stays usable after a throw.

## Limits and frames

No limit has a default. Each is answered at once when it is reached.

- `engine_limits::requests`: a stream takes 1 plus its `stream_options::sends`, a UDP socket
  its `receives` plus its `sends`. A **closing** connection keeps its share. For `N`
  connections with two sends: `3 * N`, and more for those that are closing.
- `engine_limits::buffers` and `buffer_size`: a stream with a read waiting holds one buffer, and
  each copied piece of a write another. The leases that readers keep come from the same pool.
- `engine_limits::close_wait`: "Closing", above.
- `datagram_limits::receives`: the socket's whole receive buffer, in datagrams. It must cover
  what arrives between two turns of the port's loop, and what the consumer leaves waiting. A
  consumer that keeps leases takes nothing from it: each datagram is copied into the caller's
  lease, and its receive is posted again at the next pass.

**Locked memory.** Windows keeps in RAM `buffers * buffer_size` plus the pool's own records and
64 bytes for each engine, and for each UDP socket `receives * (receive_size + 64) + sends *
(send_size + 128)`, each size rounded up to 64 bytes. `locked_bytes()` says it for both.

## Known hazards

- **A closed connection holds its place until the peer closes**, for `close_wait` at most.
- **A completed write is not a delivery** ("Closing").
- **A datagram without a posted receive is lost, and nobody counts it.** Windows reports no
  such drop, and `SO_RCVBUF` does not help. `datagram_stats::dry` counts the times that every
  receive was used up, when drops were possible.
- **A waiting read holds a buffer**, on an idle connection too.

## Not supported

- Receiving several datagrams coalesced into one buffer: Windows accepts the option on such a
  socket. Whether it applies it is not known: over loopback it coalesces for no socket.
- Sockets of an ordinary listener or `connect`: open them with `registered_io`.
- Waiting for data without a buffer: Windows fails a receive of zero bytes.

## Verification

All run on Windows over loopback (decision 0210 item 5), in the `windows-clang` preset.
Mutations: `tests/mutations.json`; those of the port's hook are in iocp's.

- `rio_contract_test` (20 cases): the stream and datagram contracts of `vtr/io/testing/`,
  over IPv4 and IPv6, unchanged.
- `rio_stream_test` (20 cases): the closes, what a cancel does, and every limit.
- `rio_datagram_test` (13 cases): bursts up to and past the depth, batches, segments, refusals.
- `rio_failure_test` (6 cases): **by injection only**, a call that Windows refuses.
- **Not tested**: a real network, loss on the way, hops that ran out, a multicast datagram's
  destination address, and a Windows without Registered I/O.

## Benchmarks

`rio_bench` compares the sockets with those of `iocp`. No numbers yet: they need a quiet
machine.
