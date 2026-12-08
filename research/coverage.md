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

2026-12-07, after the tests listed below:

| Component | Lines | Functions | Branches |
|---|---|---|---|
| drivers/virtio |  96.3% of 381 |  94.2% |  84.4% |
| libraries/acpi |  95.3% of 86 |  90.0% |  98.6% |
| libraries/allocators |  90.5% of 148 |  87.5% |  70.7% |
| libraries/allocators-hosted |  97.1% of 35 | 100.0% |  85.7% |
| libraries/async-io |  91.7% of 662 |  95.6% |  60.1% |
| libraries/buffer |  95.7% of 232 | 100.0% |  66.0% |
| libraries/core |  83.3% of 132 |  93.3% |  56.7% |
| libraries/coro |  95.6% of 160 |  95.0% |  61.9% |
| libraries/dhcp |  94.8% of 504 |  92.6% |  69.9% |
| libraries/ethernet |  99.3% of 138 | 100.0% |  85.0% |
| libraries/executor |  94.2% of 294 |  92.8% |  75.0% |
| libraries/http |  90.7% of 1381 |  87.0% |  71.2% |
| libraries/ip |  98.5% of 204 |  95.8% |  91.4% |
| libraries/mdns |  95.0% of 543 |  88.8% |  77.0% |
| libraries/netstack |  92.1% of 1625 |  90.4% |  79.9% |
| libraries/pci |  99.3% of 135 |  98.1% |  86.8% |
| libraries/pools |  99.2% of 119 |  95.7% |  67.5% |
| libraries/random |  90.4% of 230 |  97.4% |  70.8% |
| libraries/random-linux |  69.2% of 13 | 100.0% |  50.0% |
| libraries/simulation |  88.1% of 548 |  93.0% |  74.2% |
| libraries/sync |  88.4% of 172 |  92.2% |  70.4% |
| libraries/tcp |  97.7% of 972 |  98.9% |  95.0% |
| libraries/telemetry | 100.0% of 25 | 100.0% | 100.0% |
| libraries/time |  89.0% of 100 |  85.5% |  88.9% |
| libraries/udp | 100.0% of 28 | 100.0% | 100.0% |
| libraries/uring |  86.7% of 669 |  88.9% |  66.3% |
| all |  92.7% of 9536 |  93.1% |  74.7% |

## Tests added for uncovered error paths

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
  the enumeration, retransmission caps beyond the configured maximum, HTTP response
  streams whose pool runs dry mid-response (the connection closes), simulated-device
  queues that never fill in the tests.
- **The simulated week and the QEMU tests** are not part of the run: the week takes
  minutes in a debug build (it runs optimized in CI's scheduled job) and the image is a
  freestanding build that the coverage runtime does not support.
