# Tests of iocp

All run on Windows (decision 0210 item 5), in the `windows-clang` preset, on loopback.
`iocp_loopback_only.cpp` ends a test program that would bind a UDP socket or listen
anywhere else, or send from a UDP socket that nobody bound, and refuses sockets and binds
on demand. `cmake/vtr.cmake` links it into every test, example and benchmark that stands
on `iocp`. Where a target says `ASKS_NAMES` it lets one other shape pass: a UDP socket on
port 0 of any address, as a resolver's, which hears only who it has asked. It does not see
what `rio` sends, whose sockets are bound before. Mutations: `mutations.json`.

- `iocp_contract_test` (34 cases): the stream, datagram, listener, socket source, stream
  source and clock contracts of `vtr/io/testing/`, over IPv4 and IPv6, and streams with
  4 KiB socket buffers.
- `iocp_ownership_test` (21 cases): the promises of decision 0211, and a server destroyed
  with an accept in flight.
- `iocp_port_test` (37 cases): the clock against Windows' counter, and its scale at seven
  frequencies over 292 years; deadlines, slots, a refused connect with a deadline, a
  cancel and an abandoned coroutine; a port destroyed before its socket, or while a
  coroutine takes long; a machine without a free port, without IPv6 or without an IPv6
  socket just now, and a Windows that does not let go (**by injection only**); addresses,
  options, packet sources, error codes, and what the guard lets pass.
- `iocp_doorbell_test` (12 cases): rings before, during and after a wait and from other
  threads, cancellation, a doorbell destroyed with its packet at each stage, and a ringer
  that is there before its port and after it.
- `iocp_unattached_test` (9 cases): the listener without a port: a client that another
  thread's port serves, its event, IPv4, a client that gave up, and what an accepted
  socket has of it.
- `iocp_limits_test` (6 cases): no descriptor for an accept (**by injection only**), a
  thousand connections at once that nobody accepts, an address not ours, multicast on the
  loopback interface, and a gather over 1 GiB.
- The examples, whose output is compared. The usage guide shows them.
- The upper layers over iocp: `tests/windows/` (HTTP, HTTP/2, TLS, QUIC, DNS, NTP, DHCP).
