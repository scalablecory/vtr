# 0211: The I/O completion port backend

- Status: proposed (decided by Claude under the owner's delegation of 2026-12-13)
- Date: 2026-12-22
- Phase: 13g
- Governs: `hal/windows/iocp/`

## Context

GAP-32: Windows needs an I/O backend under the async-io concepts, the counterpart of
`hal/linux/uring`. Windows' own model is the completion port: an overlapped call starts an
operation, Windows works on the caller's buffer and on a structure the caller provides
(the OVERLAPPED), and a packet on the port reports the end. A canceled operation ends the
same way, later. So the hard part is what stays alive, and until when.

## Alternatives

1. A readiness loop over `WSAPoll` or `select`: no OVERLAPPED to keep, but a system call
   per wait over every socket, and not what the later Registered I/O and I/O rings build on.
2. A completion port behind Windows' thread pool: threads we do not own resume coroutines,
   against the single-core model.
3. A completion port owned by one thread, its operations in the slot table async-io
   already has. The one chosen.

For operations that end inside their call: let Windows queue a packet for them as for any
other (one path, but a trip through the port for each), continue the coroutine inline (the
fastest, but a stream that is always ready never lets the thread go), or keep them on a
list that the next poll delivers.

For the timer: the wait's own timeout (rounded to the 15.6 ms tick), `timeBeginPeriod`
(changes the tick for the machine), a busy wait, or a high-resolution timer whose firing
is queued on the port.

## Decision

- **1. One port, one thread, no executor.** `iocp::port` is an
  `io::blocking_event_source`. The executor takes it as it takes a ring, and a program
  without an executor drives it alone. Nothing wakes it from another thread yet.
- **2. All that Windows touches lives in the operation's slot.** The lease, the
  OVERLAPPED, the datagram's message and addresses, and an accept's addresses are in
  `op_payload`, in a table whose slots do not move. A slot is freed by its one terminal
  completion and by nothing else. The table of promises below says what ends each.
- **3. Results come from `poll()` only.** A socket is attached with
  `FILE_SKIP_COMPLETION_PORT_ON_SUCCESS`, so an operation that ends inside its call queues
  no packet. The port puts it on a list of its own and delivers it from the next poll, as it
  does a failure the call itself reports. A coroutine never continues inside the call that
  started its operation.
- **4. A provider whose sockets are not real handles is refused** (`XP1_IFS_HANDLES`, a
  layered provider of old security software): with one, item 3's flag does not hold and
  an operation could be reported twice.
- **5. A socket knows its operations.** They are linked through their slots, and a move of
  the socket takes them along, so `CancelIoEx` always gets the socket's handle. No table
  from handle to operations is needed.
- **6. Close is immediate.** It marks the socket's operations closed, cancels them all and
  closes the socket. The number may be reused at once, because an operation holds the
  socket object and not its number. This differs from uring, whose close waits for the last
  operation.
- **7. A send canceled in Windows' hands ends the write side.** Windows reports it with 0
  bytes though a part may be sent, so no later byte may follow it. The write says
  `canceled`, and later writes and `shutdown_write` throw `state_conflict` (`closed`). The
  read side goes on.
- **8. `flush_and_shutdown_write` is a send, then `shutdown` at its end,** done by the port
  whether or not anyone still waits. A stream closed in between reports `closed`.
- **9. Deadlines use a high-resolution timer.** Its firing reaches the port through a wait
  completion packet. Microsoft documents those functions but no SDK header declares them,
  so the backend does. On a Windows without such a timer (before 10 version 1803) the port
  uses the wait's own timeout, up to a tick late, and `port::timer()` says which it has.
- **10. Ports are held exclusively** (`SO_EXCLUSIVEADDRUSE`), unless a UDP socket asks to
  share. A UDP socket that asks for any port gets a random one (`SO_RANDOMIZE_PORT`):
  Windows otherwise hands them out in order, which RFC 5452 forbids a resolver.
- **11. IPv6 sockets are dual-stack,** as uring's and the native stack's.
- **12. ICMP errors end no receive unless the socket asks** (`report_unreachable`; Windows'
  own default is that they do). An unconnected socket of Linux or of the native stack
  reports none, and the upper layers' loops are written against those: an NTP or QUIC
  server waits after each failed receive, 1 ms doubling to a second. A dozen datagrams from
  a client that closes its port would keep every other client waiting for three seconds
  (Evidence).

What the port promises, and what ends each promise (the tests are cases of
`hal/windows/iocp/tests/iocp_ownership_test.cpp`, but for the connects in
`hal/windows/iocp/tests/iocp_port_test.cpp`):

| Promise | Ends with | Test case |
|---|---|---|
| A receive's buffer and OVERLAPPED stay while Windows may write | its terminal completion, even with the coroutine gone | "an abandoned receive keeps its buffer until Windows lets go" |
| A send's bytes stay while Windows may read | the same | "an abandoned send keeps its buffer until Windows lets go" |
| The slots outlive every operation | the port's destructor, which waits for the last | "a port destroyed with operations in flight waits for Windows to end them" |
| An operation ended inside its call keeps its slot and lease | the next poll | "an operation that ended inside its call and is abandoned gives its lease back" |
| Every operation of a closed socket ends, as closed | its completion after the close | "closing a socket ends each of its operations as closed, the leases back" |
| A closed stream's send does not wait for the peer | the cancel in the close | "a stream closed with a send waiting for the peer gives its buffer back" |
| An operation can be canceled wherever its socket moved | the socket's close | "a stream moved with a read in flight takes it along" |
| A result, once there, stays | its delivery | "a cancel or close after an operation ended does not change its result" |
| Nothing follows a send of unknown length | the stream's close | "a send canceled while Windows sends it closes the write side" |
| A shutdown that was asked for happens | the send's end, or the close, which reports it | "a shutdown write abandoned after Windows took it still shuts down", "a shutdown write whose stream closes before the shutdown throws closed" |
| An accept's socket is closed when nobody takes it | a stream owning it | "an abandoned accept closes the socket it had opened", "an accept abandoned after its connection came closes the connection" |
| A connect's socket lives while Windows tries | the cancel, a deadline or the coroutine's end | "a deadline ends a connect that Windows is still trying", "a connect abandoned while Windows tries it closes its socket" |

## Consequences

- A refused connection takes two seconds: Windows tries three times. A deadline or a
  cancel ends it at once.
- A program that needs to wake the port from another thread waits for a doorbell, which
  `PostQueuedCompletionStatus` would make small.
- Every operation that ends inside its call waits for the next poll. Continuing inline with
  a budget could save that pass; it is a later experiment, against numbers.
- Item 4's refusal, item 9's fall-back on an old Windows and an accept without a free
  descriptor cannot be produced on the test machine. The fall-back itself is tested by
  asking for it.

## Evidence

Probes on the owner's PC, Windows 11 (build 26300), over loopback, 2026-12-22:

- A receive of a longer datagram always goes pending and ends with `ERROR_MORE_DATA`, so
  item 3's flag leaves no doubt about it.
- With a 4 KiB send buffer, one 8 MiB send is taken whole at once and the second waits;
  canceled, it reports 0 bytes.
- `closesocket` alone ends a pending UDP receive. A pending TCP send needs the cancel: the
  test of the table fails without it.
- `AcceptEx` goes pending even when a connection already waits.
- A wait's own timeout ends about 15.6 ms late at worst. The high-resolution timer asked
  for 20 to 200 microseconds ends after about 515, for 1000 after 1529, for 20000 after
  20047, and never early. Arming it costs 0.34 microseconds, and tying it to the port 0.77.
- An NTP server with 12 refusals waiting answered a good client's query after 3027 ms with
  Windows' default. With item 12 no refusal reaches it (`tests/windows/layers_test.cpp`).
- A Registered I/O socket takes `SIO_UDP_CONNRESET` and refuses `SIO_UDP_NETRESET`
  (`WSAEOPNOTSUPP`), so hops that ran out can still end one of its receives.
- UDP ports asked for without `SO_RANDOMIZE_PORT` came as 58455, 58456, 58457 and so on.
- `IP_PKTINFO` on a dual-stack IPv6 socket is refused once the socket is bound.
