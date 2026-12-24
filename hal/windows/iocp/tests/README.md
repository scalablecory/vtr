# Tests of iocp

All run on Windows (decision 0210 item 5), in the `windows-clang` preset, on loopback.
`iocp_loopback_only.cpp` ends a test program that would bind a UDP socket or listen
anywhere else, and refuses sockets and binds on demand. Mutations: `mutations.json`.

- `iocp_contract_test` (34 cases): the stream, datagram, listener, socket source, stream
  source and clock contracts of `vtr/io/testing/`, over IPv4 and IPv6, and streams with
  4 KiB socket buffers.
- `iocp_ownership_test` (21 cases): the promises of decision 0211, and a server destroyed
  with an accept in flight.
- `iocp_port_test` (31 cases): the clock against Windows' counter, and its scale at seven
  frequencies over 292 years; deadlines, slots, a refused connect with a deadline, a
  cancel and an abandoned coroutine, a machine without a free port, a port destroyed
  before its socket, addresses, options, packet sources and error codes.
- `iocp_doorbell_test` (11 cases): rings before, during and after a wait and from other
  threads, cancellation, and a doorbell destroyed with its packet at each stage.
- `iocp_limits_test` (5 cases): no descriptor for an accept (**by injection only**), an
  address not ours, multicast on the loopback interface, and a gather over 1 GiB.
- The examples, whose output is compared. The usage guide shows them.
- The upper layers over iocp: `tests/windows/` (HTTP, HTTP/2, TLS, QUIC, DNS, NTP, DHCP).
