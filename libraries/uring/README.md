# uring

Status: experimental (0.1.0). Linux only (hosted). Decision 0017.

From-scratch io_uring backend: raw syscalls, no liburing.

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

## Verification
`uring_test` (stream/datagram/clock contracts over loopback, abandonment), `uring_tap_netns`
(packet contract on a TAP in a network namespace), `uring_echo_examples`.
