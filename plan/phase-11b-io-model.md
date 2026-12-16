# Phase 11b: One I/O model

From the gap review (`plan/reviews/2026-12-11-gaps/`, files 03 to 08). Placed by Claude
under the delegation, 2026-12-11. Split on 2026-12-13 (the owner): the epoll and Windows
backends are [phase 11c](phase-11c-io-backends.md).

The owner's direction (2026-12-11):
- buffer rings in the io_uring backend are required;
- more backends are wanted (phase 11c);
- the I/O concepts must be general enough that what is built on them is "built in just
  one way", at maximum performance, paying only for what is used.

The design (decision 0053, buffer sources; decision 0054, the stream contract; file 07,
parsing kernels) replaces the stream contract that M1 to M3 were declared on. It is
judged on a prototype's numbers before either record is accepted.

Order (the owner, 2026-12-13; it was placed after phase 11 before): the prototype and
its verdict come before phase 11's HTTP/3 and connection pool, so that those are written
once, on the contract that stands. Phase 10's TLS adapter and phase 11's HTTP/2 and QUIC
are already written against the current contract. They move by adapter first, then
natively.

Moved forward (the owner, 2026-12-14; `plan/reviews/2026-12-14-plan-reorganization.md`,
question 3): the prototype and verdict are the showcase lane's h3 step (`PLAN.md`,
"Ordering"), their measurements taken in the machine's quiet windows. "IPv6 on the
hosted sockets" goes earlier still, for 12g's (e): it does not wait for the verdict.

## The prototype

On its own ad-hoc branch, measured against main with `tools/perf/ab.py` on a quiet
machine. The steps are file 08's, "The I/O prototype".

- [ ] The `stream` concept, `io::reader`, `io::send_ring`, and adapters to and from
      `byte_stream` in `async-io`. The simulator's stream is built on them. The contract
      suite is rewritten, including "no byte touched after completion" and "an abandoned
      operation panics".
- [ ] A `parse` library (kernel helpers, the seam iterator, `check_splits`) with the
      HTTP/1.1 request head as a kernel. It must stay within noise of today's parser (763
      ns for a 480-byte head), unsplit and split at every offset. The owner decided
      against a coroutine kernel.
- [ ] `uring::tcp_stream` on the contract with a buffer ring, then the `http` server on
      it: through the adapter first, then natively, with each refill policy. Measure the
      cost per request, the system calls, and the memory per idle connection.
- [ ] A TLS record adapter over it, using phase 10's record code.
- [ ] Parts counting in `buffer_pool` and `lease::split_front`, benchmarked against
      `basic_slice` and `std::shared_ptr`.
- [ ] The holes file 08 lists as not covered, each answered in the prototype's write-up:
  - multicore: per-core rings, moving a connection between cores, a send ring with
    several writers;
  - encoders that write headers and frames straight into the send ring;
  - memory under pressure: an empty pool, a slow reader pinning buffers, a budget;
  - serving a file to a socket;
  - accept, connect, listeners, datagrams and timers under the new shape;
  - the constrained profile's per-stream state and code size;
  - the breaking-change policy for the preview libraries.

  It also settles file 08's questions 3 (HTTP field values whole or in pieces; whole is
  the default) and 4 (vector over-reads into slop) by measurement.
- [ ] The verdict, recorded in decisions 0053 and 0054. Accept 0054 if the TCP stream
      and HTTP server steps show no regression in cost per request, with the expected
      drop in idle memory and system calls, and the parsing step shows the kernel within
      noise of the hand-written parser. Otherwise 0053 stands alone, and the parsing
      design is judged separately.

## After the verdict

- [ ] The contract as accepted, across the simulator, `uring` and the native stack
      (GAP-28, GAP-30).
- [ ] io_uring provided buffer rings and multishot receive (GAP-26):
  - `IORING_REGISTER_PBUF_RING` over the pool's memory, with headroom;
  - single-shot `IOSQE_BUFFER_SELECT` first, then multishot with a bounded queue that
    re-arms on `ENOBUFS`;
  - abandoned receives return their buffer;
  - exhaustion suspends rather than spinning;
  - leases are released on the owning core (checked in debug builds).

  With it, GAP-27's companion items:
  - multishot accept (1);
  - registered buffers for zero-copy sends and `block_file` (2);
  - one enter instead of two when a loop pass both submits and waits (4);
  - a registered ring descriptor (6).
- [x] IPv6 on the hosted sockets: `uring`'s TCP and UDP over `sockaddr_in6`. The Linux
      composition lags the no-OS one there, and the three-implementations rule is unmet
      for IPv6 streams and datagrams (GAP-29). `vtr/uring/net6.hpp`: `tcp6_stream`,
      `tcp6_listener`, `connect` and `udp6_socket`, dual-stack as the native stack's
      (`IPV6_V6ONLY` off whatever `net.ipv6.bindv6only` says, IPv4 peers mapped, the
      destination from `IPV6_PKTINFO`); `uring_ipv6_test` runs the stream and datagram
      contracts over ::1 and over IPv4 through them (the native stack and the simulator
      pass the same suites), mutations in `uring`'s `tests/mutations.json`.
  - [ ] Multicast group joins and the hop limit on `udp6_socket` (the IPv4 socket's
        `multicast_group` and `set_ttl`): no Linux composition needs them until a Linux
        mDNS or DHCPv6 part.
  - [ ] IPv6 socket and stream sources for a resolver (`udp6_socket_source`,
        `tcp6_stream_source`), and a scope id for link-local peers.
- [ ] Later, below the items above, each measured first:
  - direct descriptors and `IORING_OP_CLOSE` (GAP-27 item 5);
  - slot payloads per operation kind (item 8).

  Not recommended by the review, and not planned: SQPOLL and `MSG_RING` wakeups.

Decisions to close: buffer sources (0053), the stream contract (0054).

Exit criteria: the verdict is recorded, and every upper layer (http, http2, tls, quic,
dns, ntp) runs on the accepted contract over the simulator, `uring` and the native stack,
passing one contract suite on each. Buffer rings are on by default in the Linux
compositions, with their numbers in the `uring` README. The other backends (epoll, IOCP,
Registered I/O, I/O rings) are [phase 11c](phase-11c-io-backends.md).
