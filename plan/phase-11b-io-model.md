# Phase 11b: One I/O model over more backends

From the gap review (`plan/reviews/2026-12-11-gaps/`, files 03 to 08). Placed by Claude
under the delegation, 2026-12-11.

The owner's direction (2026-12-11):
- buffer rings in the io_uring backend are required;
- more backends are wanted: Linux epoll, Windows IOCP, Registered I/O and I/O rings;
- the I/O concepts must be general enough that what is built on them is "built in just
  one way", at maximum performance, paying only for what is used;
- Windows is built with clang and the Microsoft ABI. It is tested in a Windows VM the
  owner provides (ask when that work starts), with Wine for development in between.

The design (decision 0053, buffer sources; decision 0054, the stream contract; file 07,
parsing kernels) replaces the stream contract that M1 to M3 were declared on. It is
judged on a prototype's numbers before either record is accepted. The phase sits after
phase 11 because phase 10's TLS adapter and phase 11's QUIC are already written against
the current contract. They move by adapter first, then natively.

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
- [ ] IPv6 on the hosted sockets: `uring`'s TCP and UDP over `sockaddr_in6`. The Linux
      composition lags the no-OS one there, and the three-implementations rule is unmet
      for IPv6 streams and datagrams (GAP-29).
- [ ] A Linux epoll backend, passing the same contract suites, with a benchmark against
      `uring` on the same workload. It is the cheapest proof that the layers above are
      written once (GAP-31).
- [ ] The Windows toolchain: clang with the Microsoft ABI, the second standard library,
      Wine for development and the owner's VM as the authority. It needs a decision
      record. Then IOCP (GAP-32; moved here from phase 14).
- [ ] Registered I/O (GAP-33), then Windows I/O rings (GAP-34), starting with the probe
      in file 06, "a socket into a file".
- [ ] Later, below the items above, each measured first:
  - direct descriptors and `IORING_OP_CLOSE` (GAP-27 item 5);
  - slot payloads per operation kind (item 8).

  Not recommended by the review, and not planned: SQPOLL and `MSG_RING` wakeups.

Decisions to close: buffer sources (0053), the stream contract (0054), the Windows
toolchain.

Exit criteria: every upper layer (http, http2, tls, quic, dns, ntp) runs unchanged on
`uring`, epoll, IOCP and the native stack, and passes one contract suite on each. Buffer
rings are on by default in the Linux compositions, with their numbers in the `uring`
README.
