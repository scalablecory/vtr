# Code coverage of the M1-path libraries

M1b phase item: coverage per library over the linux-clang tests and the fuzz corpora, with
every uncovered error path either tested or given a reason. Reproduce with
`tools/coverage/coverage.py` (the `linux-coverage` preset: Clang 20 source-based
coverage, debug; every ctest test except the simulated week and the QEMU tests, which
includes the `*_fuzz_replay` tests over each committed corpus and the namespace tests of
the Linux compositions). `--uncovered LIB` lists what a library leaves uncovered.

Header code compiled into several binaries is merged per line, branch and function
(covered if any binary covers it); one `llvm-cov` call over all binaries instead keeps a
single version of such code and reports the others' calls as uncovered. Branches are
lcov's branch outcomes, so they read lower than `llvm-cov report`'s branch column.
Functions and branches are counted per template instantiation; lines are merged.

Forked test children end with `vtr::testing::exit_child`, which writes the child's
profile before `_exit` (before 2026-12-08 they did not, so code that only children ran,
such as the failing-socket and empty-pool spin tests, counted as uncovered).

2026-12-08, the phase 6c rerun (M1c), after the tests listed below:

| Component | Lines | Functions | Branches |
|---|---|---|---|
| drivers/virtio |  94.0% of 546 |  92.2% |  78.4% |
| libraries/acpi |  95.3% of 86 |  90.0% |  98.6% |
| libraries/allocators |  92.7% of 192 |  97.1% |  66.4% |
| libraries/allocators-hosted |  97.1% of 35 | 100.0% |  85.7% |
| libraries/async-io |  92.0% of 774 |  91.8% |  59.8% |
| libraries/buffer |  95.7% of 234 | 100.0% |  66.7% |
| libraries/core |  93.0% of 158 |  98.6% |  65.2% |
| libraries/coro |  93.8% of 225 |  84.9% |  71.1% |
| libraries/dhcp |  96.8% of 525 |  87.2% |  56.8% |
| libraries/ethernet |  99.3% of 140 | 100.0% |  79.8% |
| libraries/executor |  97.0% of 329 |  95.6% |  71.3% |
| libraries/http |  92.6% of 1459 |  82.7% |  63.1% |
| libraries/ip |  99.0% of 289 |  96.7% |  92.1% |
| libraries/mdns |  96.3% of 595 |  70.9% |  52.8% |
| libraries/netstack |  95.9% of 1846 |  95.2% |  83.7% |
| libraries/pci | 100.0% of 135 | 100.0% |  86.8% |
| libraries/pools |  98.5% of 132 |  95.2% |  63.4% |
| libraries/random |  91.7% of 230 |  97.4% |  71.2% |
| libraries/random-linux |  69.2% of 13 | 100.0% |  50.0% |
| libraries/simulation |  90.2% of 563 |  94.1% |  74.5% |
| libraries/sync | 100.0% of 217 |  98.1% |  74.0% |
| libraries/tcp |  97.1% of 1191 |  99.2% |  93.4% |
| libraries/telemetry | 100.0% of 25 | 100.0% | 100.0% |
| libraries/time |  97.1% of 104 |  96.6% |  85.0% |
| libraries/udp | 100.0% of 28 | 100.0% | 100.0% |
| libraries/uring |  87.0% of 772 |  89.6% |  69.4% |
| all |  94.4% of 10843 |  89.7% |  69.6% |

Against 2026-12-07 (all: 92.7% of 9536 lines, 93.1% of functions, 74.7% of branches),
lines rose while functions and branches fell. Phase 6c added template instantiations
that only failure tests run: the mDNS responder and the DHCP client over
`io::testing::failing_datagram_socket`, whose success paths never execute, and the HTTP
server over handlers that exist to fail. Each is a separate set of functions and branches,
so mDNS reads 70.9% of functions with 96.3% of its lines run.

## Tests added in the phase 6c rerun

- mDNS: the responder with its buffer pool empty waits, then serves once the pool
  refills. This found a bug: with no buffer it counted unsent probes and announcements
  and claimed its name having sent nothing (RFC 6762 8.1). An unsent one now goes again
  and is counted in `send_failures`.
- netstack: a full UDP receive queue drops and counts, then takes datagrams again (the
  M1 mDNS flood never reached it); fragments arriving while the reassembly pool is empty
  are dropped and counted.
- HTTP streaming: a response shorter than its declared Content-Length closes the
  connection; trailers that do not fit with the last chunk go in another buffer, and a
  fifth is refused; a response stream that cannot get a buffer fails and stays failed.
- DHCP: unanswered SELECTING REQUESTs give up after `request_attempts` and DISCOVER
  again; an ACK of a broadcast, multicast or zero address is not taken.
- Decision 0022's deviations (TCP initial window, RTO floor, TIME-WAIT, soft ICMP; the
  one DHCP gateway), from the same phase item list.

## Tests added for uncovered error paths (2026-12-07)

- DHCP: a NAK to a renewal drops the lease and starts over (RFC 2131 4.4.5).
- mDNS: two truncated queries in one wait merge into one answer; a truncated QU question
  gets a deferred unicast answer.
- HTTP (buffered handler): 408 for a body that stops arriving (length and chunked), 400
  for a malformed chunk size, and 503 when every response buffer is in use. The last one
  found a bug: the 503 itself needed a response buffer, so the client saw only a close.
  It is now written into the connection's input buffer, which the request no longer
  needs.
- netstack: ports in use, listener and UDP slots exhausted, datagrams too large, without
  a route and on a closed socket, connecting without an address, and a listener closed
  with a completed connection in its backlog (the client is reset).
- virtio: a device without queues, a ring too small for a chain, too few receive buffers
  (everything taken is released), and the locally administered MAC without
  VIRTIO_NET_F_MAC.
- async-io: every `io::error` has its own name; uring: the errno mapping; core: the
  little-endian loads and stores.

## What stays uncovered, by reason

- **Operating-system failures** (uring, random-linux, allocators-hosted, the TAP device):
  `socket`, `bind`, `setsockopt`, `io_uring_setup`, `mmap`, `open("/dev/net/tun")` and
  `getrandom` failing, and a full submission queue. Reaching them needs fault injection
  into the kernel interface, which the project does not have; each returns the mapped
  `io::error` and closes what it opened, which review checked.
- **Contract-suite failure reporting** (`vtr/io/testing/*`, `vtr/random/testing/*`,
  `vtr/allocators/testing/*`): the lines that describe a failure run only when an
  implementation fails its contract.
- **Panics and assertions** (`core/panic.hpp`, `VTR_ASSERT` arms): they end the process.
- **Code only the bootable image runs, or nothing calls yet**: ACPI's identity mapper (the
  default translation on the UEFI platform; the tests translate over test memory),
  `to_string` of TCP states (diagnostics), and plain
  accessors (`valid`, `active`, `pending`, `capacity`, `ssthresh`, move assignment
  of listeners and simulated sockets) that only examples and debugging call.
- **Compile-time tables** (`http/parser.hpp` `is_tchar_slow`): evaluated by the
  compiler, so never executed at run time.
- **Defensive branches** that a valid peer or caller cannot reach and the fuzzers have
  not: an inconsistent IPv4 fragment set already rejected earlier, a DHCP state outside
  the enumeration, retransmission caps beyond the configured maximum, simulated-device
  queues that never fill in the tests, an HTTP response head larger than its buffer's
  512-byte header room (only a handler with very long fields reaches it; the 500 path is
  the same `send_error` the tested 4xx paths use).
- **Socket failures inside a send** (HTTP, DHCP, mDNS): the simulated and native streams
  fail a send only after the peer is gone, which the tests reach for reads but not at
  every send site; each send site checks the result and fails the connection or counts
  `send_failures`, which review checked.
- **TCP's state names and the stream options M1 does not set** (`set_quickack`,
  `set_keepalive`, `urgent_offset` on `net::tcp_stream`): the TCP state machine's tests
  cover the behaviours through `tcp::connection`; the stream wrappers are one-line
  forwards.
- **The simulated week and the QEMU tests** are not part of the run: the week takes
  minutes in a debug build (it runs optimized in CI's scheduled job) and the image is a
  freestanding build that the coverage runtime does not support.
