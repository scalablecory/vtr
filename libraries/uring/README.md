# uring

Status: experimental (0.1.0). Linux only (hosted). Decision 0017.

From-scratch io_uring backend: raw syscalls, no liburing.

Untrusted input: none (the kernel parses the network; completions come from the kernel)
Footprint gate: `uring_footprint`, `m1_footprint_linux`, `m1_footprint_tap`

## Public API
- `vtr/uring/ring.hpp`: `ring` (an `io::blocking_event_source`), `monotonic_clock`.
- `vtr/uring/net.hpp`: `tcp_stream`, `tcp_listener`, `connect()`, `udp_socket` (with
  multicast options), `interface_address()`.
- `vtr/uring/tap.hpp`: `tap_device`, a `packet_device` over `/dev/net/tun`.
- Examples: `examples/tcp_echo.cpp`, `examples/udp_echo.cpp` (no executor: the ring is the
  loop).

## Ownership and lifetime
Each operation owns its lease in a ring slot until the terminal CQE, even if the awaiting
coroutine is destroyed. Closing a socket cancels its operations. The ring must outlive its
sockets; destroying the ring waits for outstanding operations.

## Cancellation
Token cancellation submits `ASYNC_CANCEL`; the operation completes with `error::canceled`
(or with data, if it won the race).

## Locality and concurrency
Single issuer: one thread per ring.

## Allocation
The op table (1024 slots) is inline in the ring; the TAP device allocates one small shared
block for in-flight accounting.

## Pay-for-use
Separate library; nothing else depends on it except Linux composition roots.

## Not supported

- liburing or any third-party code (from scratch, decision 0017).
- Registered buffers and files, multishot receives, SQPOLL, `IORING_OP_SEND_ZC`.
  `write_owned` is an ordinary `MSG_WAITALL` send: the kernel still copies, the lease is
  just released after it.
- IPv6 sockets, Unix sockets, files and block I/O.
- Kernels without single-mmap rings, extended enter arguments, no-drop completions or
  the probed opcodes: the ring refuses to start rather than degrade.

## Verification
`uring_test` (stream/datagram/clock contracts over loopback, abandonment), `uring_tap_netns`
(packet contract on a TAP in a network namespace), `uring_echo_examples`.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py uring_bench`.

| Benchmark | ns/op |
|---|---|
| NOP submit and complete, one per enter | 680 |
| NOP submit and complete, 32 per enter (per 32 NOPs) | 3769 |
| UDP 64-byte datagram over loopback, send and receive | 5190 |
