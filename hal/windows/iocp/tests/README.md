# Tests of iocp

All run on Windows (decision 0210 item 5), in the `windows-clang` preset, on loopback.
`iocp_loopback_only.cpp` ends a test program that would bind a UDP socket or listen
anywhere else, or send from a UDP socket that nobody bound, and refuses sockets and binds
on demand. `cmake/vtr.cmake` links it into every test, example and benchmark that stands
on `iocp`. Where a target says `ASKS_NAMES` it lets one other shape pass: a UDP socket on
port 0 of any address, as a resolver's, which hears only who it has asked. A program may
name one machine on Hyper-V's Default Switch, once, which its UDP sockets then may
`connect` to. It does not see what `rio` sends, whose sockets are bound before. Mutations:
`mutations.json`.

The same file ends a program with a failure when it leaves more than 500 of Windows' ports
in use. Windows has 16,384 for outgoing connections, for all programs together, and the
end that closes a connection first keeps its port for two minutes; without a free one the
next test's `connect` fails with 10048. So a test's clients end with a reset, or let the
server close first. The count is of clients of the program's own listeners: a test whose
clients and server are two programs has to see to it alone.

- `iocp_contract_test` (39 cases): a flush of no bytes, which Windows never sees; the
  stream, datagram, listener, socket source, stream source and clock contracts of
  `vtr/io/testing/`, over IPv4 and IPv6, and streams with 4 KiB socket buffers; the write
  levels' contract, less the two cases that ask what Windows was given.
- `iocp_receive_test` (29 cases): the receive contract over IPv4, IPv6, one small buffer
  and a small bound, and today's `read` made of it; that a wait holds no buffer; the line
  for the pool's buffers, each way out of it, and random readers who share few; every end
  against a receive that Windows has; and what a reset drops.
- `iocp_ownership_test` (22 cases): the promises of decision 0211, a server destroyed with
  an accept in flight, and a reset that a write hears before the reads.
- `iocp_port_test` (41 cases): Windows' own number in a refused bind; the clock against
  Windows' counter, and its scale at seven frequencies over 292 years; deadlines, slots, a
  refused connect with a deadline, a cancel and an abandoned coroutine; a port destroyed
  before its socket, or while a coroutine takes long; a machine without a free port,
  without IPv6 or without an IPv6 socket just now, and a Windows that does not let go
  (**by injection only**); addresses, options, packet sources, error codes, and what the
  guard lets pass.
- `iocp_doorbell_test` (12 cases): rings before, during and after a wait and from other
  threads, cancellation, a doorbell destroyed with its packet at each stage, and a ringer
  that is there before its port and after it.
- `iocp_processor_test` (4 cases): UDP sockets of one port that each name a processor: who
  gets in beside them, over both families, and where 512 senders come with a socket for
  each processor of the computer.
- `iocp_unattached_test` (10 cases): the listener without a port: a client that another
  thread's port serves, its event, IPv4, a client that gave up, and what an accepted
  socket has of it; and the guard's count of ports.
- `iocp_limits_test` (6 cases): no descriptor for an accept (**by injection only**), a
  thousand connections at once that nobody accepts, an address not ours, multicast on the
  loopback interface, and a gather over 1 GiB.
- `iocp_cancel_race_test` (1 case): another thread sends a datagram at the moment at which
  its receive is canceled, 5,000 times; the receive ends with it, or the next one gets it.
  The same with refusals, 1,500 of them, was tried by hand and lost none: Windows reports
  too few in a second for a test of it.
- The examples, whose output is compared. The usage guide shows them.
- The upper layers over iocp: `tests/windows/` (HTTP, HTTP/2, TLS, QUIC, DNS, NTP, DHCP).
