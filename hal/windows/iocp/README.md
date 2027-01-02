# iocp

Status: experimental (0.1.0). Windows only.

Names: target `vtr::iocp`, include `<vtr/iocp/...>`, namespace `vtr::iocp`.

Windows' sockets over an I/O completion port, under the async-io concepts (decision 0211):
the counterpart of `hal/linux/uring`. A program drives the port alone or hands it to an
executor. It does no name resolution, and files are `hal/windows/ioring`'s, which the same
port serves. [USAGE.md](USAGE.md) shows it in use.

- The port (`io::blocking_event_source`): completions, and deadlines from a
  high-resolution timer. Its operations in flight grow with the memory it can get
  (decision 0124).
- TCP streams (`io::byte_stream`, owned and gather writes, abort) and listeners.
- TCP streams that receive by wait, look and consume (`io::receive_stream`, decision
  0297): one that waits holds no buffer.
- UDP sockets with each datagram's destination, multicast options and TTL, which can be
  told never to cut a datagram into fragments, and the socket sources a DNS resolver
  takes.
- Everything over IPv4 and over IPv6, where sockets are dual-stack: an IPv4 peer appears
  as a mapped address.
- A doorbell that any thread rings to wake the port's (decision 0214), also by a ringer
  that is there before the port and after it.
- A listener that belongs to no port, whose connections any port can serve.
- A hook for another completion queue served by the same loop (`packet_source`), and the
  option `registered_io`, which opens a socket for `hal/windows/rio`.

API: `vtr/iocp/port.hpp` (`port`, `monotonic_clock`, `from_win32`, `packet_source`),
`vtr/iocp/net.hpp` (`tcp_stream`, `tcp_listener`, `connect`, `udp_socket`,
`udp_socket_source`, `tcp_stream_source`, and `tcp6_stream` and the others for IPv6),
`vtr/iocp/receive.hpp` (`receive_buffers`, `tcp_receive_stream`, `tcp6_receive_stream`),
`vtr/iocp/doorbell.hpp` (`doorbell`, `ringer`),
`vtr/iocp/unattached.hpp` (`unattached_listener`).
Without an executor, the port is the only loop: `examples/iocp_echo.cpp`.

Untrusted input: none (Windows parses the network; the ancillary data comes from it).
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8).

## Files

- `include/vtr/iocp/port.hpp`: `port`, `socket_handle` (a socket and its operations in
  flight), `op_payload` (what an operation keeps), addresses and error codes.
- `include/vtr/iocp/net.hpp`: the sockets, their options and sources, and `connect`.
- `include/vtr/iocp/receive.hpp`, `src/receive.cpp`: the streams that receive by wait,
  look and consume, and the buffers that they share, linked only where used.
- `include/vtr/iocp/doorbell.hpp`, `src/doorbell.cpp`: the doorbell, linked only where used.
- `include/vtr/iocp/unattached.hpp`: a listener without a port, for a thread that accepts
  for others.
- `src/native.hpp`: an operation's storage as Windows sees it, and ntdll's functions.
- `src/port.cpp`: the port, its timer, cancellation and close.
- `src/net.cpp`: the operations and the sockets' opening.

## Ownership, cancellation, allocation

An operation's lease, and everything else Windows reads or writes for it, is in the port's
slot until the terminal completion, even when the coroutine that waited is gone. Decision
0211 lists each promise with what ends it and its test.

A cancel (a token, or destroying the awaiter) asks Windows, and the operation still
completes, from a later `poll()`: with `canceled`, or with its result if that came first.
Closing a socket cancels all its operations, which complete as `closed`, and closes it at
once. A socket may be moved with operations in flight. A port outlives its sockets, and
its destructor waits for the last completions. It panics when a socket with an operation
is still open, for that operation may never end: a coroutine that was started and left
holds such a socket. It panics too when a coroutine that it resumes starts an operation on
an open socket.

A `tcp_receive_stream` keeps what it received until its reader consumes it, each buffer
until its last byte is consumed and its last lease is gone. Windows never has one of these
buffers: a wait is a receive of zero bytes, and a second call, which doesn't wait, takes
what is there. The `receive_buffers` outlive every open stream (else a panic), and the
pool every lease of `take()`.

A doorbell is the one object here that other threads touch, and only through `ring()`,
which allocates nothing and cannot fail. Destroy it, on the port's thread, when nobody can
ring it any more and no wait is pending. A wait that is canceled or abandoned leaves its
rings for the next. A `ringer` is an object of its own for threads that ring while no port
is there: it outlives the doorbells that are opened on it, one at a time.

An `unattached_listener` is of one thread at a time. What it accepts is a socket's number,
which the caller attaches to a port or discards.

A port belongs to one thread. Its slots come from `alloc::pages` in 16 KiB chunks, or from
the `io::op_page_source` it is given. An operation that cannot get one fails at once with
`no_buffer_space`, its buffer kept by the caller. `connect` is a coroutine; every other
operation is an awaiter with no frame.

### Errors

Windows' codes become `io::error` in `from_win32`, whether a call or a completion reported
them.

- Reads and writes throw `connection_failure` (reset, aborted, timed out),
  `state_conflict` (`closed`: a stream closed before or during the operation, a write
  after the shutdown or after a canceled one), `invalid_argument` for a read into a full
  lease, and `io_failure`. Values: the bytes moved, 0 at end of stream, `canceled`,
  `no_buffer_space`.
- `shutdown_write()` throws `state_conflict` (`closed`, or `not_connected` after a reset).
- A `tcp_receive_stream`'s `wait` returns and throws what `vtr/io/receive_stream.hpp`
  says. Its constructor throws `invalid_argument` for a pool whose buffers have no room
  behind `io::received_pieces::head_size` and for a `most_unread` of 0 or over 1 GiB, and
  the socket stays the caller's.
- `connect` throws `connection_failure` (`connection_refused`, `timed_out`, no route,
  reset), `invalid_argument` (`address_unavailable`), `out_of_space` when it finds no port,
  `state_conflict` (`address_in_use`) when the port it found was last used with this peer
  moments ago, and `io_failure`. Values: the stream, `canceled`, `no_buffer_space`.
- `listen` and `bind` throw `state_conflict` (`address_in_use`), `invalid_argument`
  (`address_unavailable`), `out_of_space` and `io_failure`, the socket closed first. Each
  has Windows' own number in `detail()`, with the domain "Windows" (`windows_code`): 10013
  for a port that another program has for itself or that Windows keeps back. Windows now
  and then refuses a bind to any port with thousands free (2 of 12,000 measured), so such
  a bind, `connect`'s too, is tried up to 8 times. Refused every time, it throws
  `out_of_space` (`no_buffer_space`), whichever code Windows gave, and without a number
  after the one for "in use": the machine has no port left. Connections that ended keep
  theirs for minutes.
- `accept`'s values are the stream and `io::is_accept_outcome`'s codes: `closed` for the
  listener's end, a connection lost before it was taken, `no_descriptors`.
- An `unattached_listener` throws as `listen`, and `invalid_argument` for `registered_io`;
  its `accept` throws nothing: a socket, `nobody`, or the code.
- A UDP receive and send keep `io::is_datagram_outcome`'s codes as values, since any host
  can forge the ICMP message behind them: on a socket bound with `report_unreachable`, a
  port unreachable is `connection_refused`, once, on the next receive. They throw
  `invalid_argument` (`message_too_long`), `state_conflict` (`closed`) and `io_failure`.
- `port`'s constructor throws `io_failure`, or `invalid_argument` (`unsupported`) where a
  layered socket provider is installed.
- `doorbell::open` throws `io_failure`, `out_of_space` or `std::bad_alloc`. A wait's values
  are true, and false when canceled.

A lease goes back to its pool before the throw. A write that threw may have sent a part.

## Limits and frames

- A deadline is met about 0.5 ms late with the high-resolution timer. A Windows without
  one (before 10 version 1803) ends waits with its 15.6 ms tick; `port::timer()` says
  which.
- A gather write sends at most 1 GiB in one operation and reports the part it sent.
- One poll takes at most 64 completions from Windows.
- A `tcp_receive_stream` takes its state (168 bytes) from the general heap, and one slot
  of the port while it waits. A receive is two calls to Windows, the wait and the one that
  takes the bytes, and one completion ([what it costs](../rio/README.md#benchmarks)).
  `wait(beyond)` leaves at most `beyond` bytes and one receive more with the stream, in
  one buffer or one block of pages, and never more than `most_unread` (1 MiB by default).
  A part whose rest has not come lies in a block of about its size (4 KiB for most).
  Where the pool has a limit and is empty, who has something to receive stands in a line,
  and has the first buffer that comes back; who only waits stays out of it.
- Random UDP ports are not even: Windows gives the port after each range it has reserved
  (`netsh int ipv4 show excludedportrange udp`) about 1 time in 100. With seven such
  ports, 6% of the picks were one of them. A resolver's source ports are that much easier
  to guess.
- Windows limits its port-unreachable reports for the whole machine: 100 in each half
  second, which all programs share (measured with plain sockets on loopback, Windows 11
  build 26300: two programs that sent as fast as they could got 50 each). With
  `report_unreachable`, a refusal may therefore never be reported: keep a deadline.

## Known hazards

- **A canceled large send ends the write side.** Windows does not say how much of it went
  out, so later writes throw `state_conflict` (`closed`). Close the stream.
- **A reset takes unread bytes with it.** Windows drops what came before a peer's reset
  and nobody had received yet, where Linux still gives it. A reader that has to know what
  was said last keeps a wait out.
- **A refused connection takes two seconds**, because Windows goes on trying, also for an
  address of the same computer. Use a deadline. A Windows server whose backlog is full
  refuses too, and those tries are how a burst of connections reaches it.
- **With `report_unreachable`, one peer's port unreachable ends another peer's receive.**
  On a UDP socket that serves many peers, a message about a datagram sent to one of them
  ends the next receive, whoever that receive was for. No datagram is lost. A loop that
  waits after each failure (the NTP and QUIC servers, up to a second) then answers
  everyone late, so the option is off by default.
- **Many receives waiting on one UDP socket cost more than one.** Windows takes longer to
  give a datagram to a receive that waits than to one that finds it in the socket's
  buffer ("Benchmarks"). Let one coroutine receive, and give the buffer room
  (`SO_RCVBUF`, through `socket()`): what finds none is dropped, and nobody is told.
- **A wait without a deadline and without an operation never ends**: no signal ends it, and
  another thread only through a doorbell that is being waited on.

## Not supported

- Windows' zero-copy paths: `TransmitFile`, and Registered I/O, which is
  `hal/windows/rio`'s. A socket opened with `registered_io` connects and accepts here; its
  data goes through rio.
- Sockets under a layered provider without real handles.
- The error queue of a UDP socket beyond what a receive reports.
- A link-local IPv6 address (`fe80::`) is out of reach on a machine with several network
  cards: `io::ipv6_endpoint` has no scope number, and Windows is told 0.
- Keeping a multicast send from this machine's own receivers: Windows gives
  `multicast_loop` to the socket that receives, where Linux gives it to the one that sends.

## Verification

All run on Windows (decision 0210 item 5), in the `windows-clang` preset, on loopback only.
[tests/README.md](tests/README.md) says what each test holds. Mutations:
`tests/mutations.json`.

- The async-io contracts over IPv4 and IPv6, the promises of decision 0211, the port's
  waits and errors, the doorbell, the listener without a port, the line for buffers, and
  the limits. No descriptor for an accept is tested **by injection only**.
- The upper layers over it: `tests/windows/` (HTTP, HTTP/2, TLS, QUIC, DNS, NTP, DHCP).
- **Not run**: the exchange stream contract (`stream_exchange_contract.hpp`); iocp has no
  native exchange stream.
- **Not tested**: a layered provider, a wildcard port held against another program.
- **Not looked at on the wire**: `never_fragment()`. A test sees the option that Windows
  holds, on sockets bound to loopback, and not on one bound to every address.

## Benchmarks

`iocp_bench` compares the awaiters with plain blocking calls; `iocp_wait_bench` prints how
late waits end. 2026-12-22 on a Ryzen 9 5950X (32 threads) with Windows 11 build 26300 and
the "High performance" power plan. **Loopback only**, both ends in one program. WSL shares
the CPU with Windows; its load was at most 0.26, and Windows' CPU use before each run at
most 5.9%.

`iocp_bench`, nanoseconds, median of 5 runs, range in brackets:

| | |
|---|---|
| UDP datagram of 64 bytes, send and receive | 5,536 (5,494-5,543) |
| the same with blocking calls and no port | 5,369 (5,317-5,370) |
| TCP request and answer of 64 bytes, one connection | 15,632 (15,503-15,815) |
| TCP bulk, per 64 KiB | 17,440 (17,208-17,452) |
| a doorbell rung and waited for, on one thread | 289 (284-296) |
| two sleeping threads wake each other by doorbell, one round | 5,210 (4,159-9,487) |

The two doorbell rows are of 2026-12-23, on the same machine: WSL's load at most 0.58,
Windows' CPU use before each run at most 4.8%.

**A UDP receive that waits.** Cycles of the one thread for a datagram of 1,200 bytes, sent
and received in bursts of 32, by Windows' calls without this library (a probe, 2026-12-24,
median of 7, on a machine that was busy):

| | receives after the burst | before it, so that they wait |
|---|---|---|
| `sendto` and `recvfrom` | 19,448 (19,274-20,606) | |
| `WSARecvFrom` | 19,214 (18,916-20,506) | 24,248 (23,510-25,278) |
| `WSARecvMsg`, which gives the destination and is what a socket here calls | 19,221 (18,903-19,487) | 27,522 (27,263-29,102) |

`rio`'s [README](../rio/README.md#benchmarks) has a server's cycles with this library's
socket, one receive waiting and 32.

One reading of the clock takes 21.2 ns (21.1-21.2); with the frequency asked for and three
divisions each time it took 23.9 (23.8-23.9). Medians of five rounds, the two in turn,
2026-12-23, load at most 0.84. An idle pass of the executor's loop over the port
(`windows_loop_bench` in `tests/windows`), one timer and one read waiting, takes 727 ns
(722-731). With the older clock three rounds of five gave 1,048 to 1,195 and two 725 and
734; why is not known, so no gain is claimed there.

`iocp_wait_bench`, how many microseconds late 1,000 waits of each length ended:

| | High-resolution timer: median, 90%, 99%, most | System tick: median, 90%, 99%, most |
|---|---|---|
| 50 us | 460, 471, 492, 955 | 15,479, 15,970, 16,216, 16,745 |
| 1 ms | 517, 533, 564, 930 | 14,526, 15,022, 15,181, 15,625 |
| 5 ms | 50, 510, 608, 911 | 10,517, 11,021, 11,258, 11,538 |
| 20 ms | 105, 485, 554, 686 | 11,130, 11,967, 12,167, 12,601 |
