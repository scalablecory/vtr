# 0011: Native I/O API shape

- Status: accepted (first cut; revisit in phase 7 with multishot and registered buffers)
- Date: 2026-12-06
- Phase: 1
- Governs: `hal/arm/`, `libraries/io/async-io/`, `libraries/platform/adc/`, `libraries/storage/block/`,
  `libraries/storage/partition/`

## Context
The I/O contracts must serve io_uring, VirtIO and a native TCP/IP stack without hiding what
each does well, and must make in-flight buffer ownership explicit (architecture 6.1, 6.4).
Research leads R-0004 and R-0005 (unverified) point at the same problem.

## Alternatives
1. Borrowed spans (`read(std::span<std::byte>)`), relying on structured lifetime to keep the
   caller frame alive. Simple, but an abandoned frame leaves the kernel or device writing
   into freed memory.
2. Owned buffers moved into the operation and returned in the completion
   (`read(lease) -> completion{status, lease}`), with backend-owned operation slots.
3. Readiness (`co_await readable(); read_nonblocking()`). Natural for epoll, wrong for
   io_uring and devices.

## Decision
Option 2.
- Interfaces are concepts in `async-io` (`byte_stream`, `stream_listener`,
  `datagram_socket`, `packet_device`, `block_device`), each with a contract suite.
- Operations return awaiters. The lease moves into the operation and comes back in
  `completion<T>` on success, error and cancellation.
- Completion-based backends keep operations in an `op_table`: slots owned by the backend,
  matched by `(index, generation)` so stale completions are ignored. Destroying a suspended
  awaiter abandons the slot; the buffer is released only at terminal completion.
  `slot_awaiter<Ops>` implements this once for every such backend (simulator, io_uring).
- Backends whose buffers never leave process memory (the native TCP stack) may keep the
  operation in the awaiter, provided abandonment cannot leave a dangling reference.
- Cancellation is a `cancel_token` argument; callbacks never resume coroutines inline.
- Completions are delivered by the backend's `poll()`; an operation that can complete at
  once completes without suspending (inline completion).
- Packet devices take a lease to transmit (`try_transmit`, fire-and-forget, bounded queue)
  and swap leases on receive.

## Consequences
- Every operation moves a 40-byte lease twice; measured as part of phase 7 benchmarks.
- Callers that want a borrowed-span API can build it on top (copying), not the reverse.
- Capability discovery is per interface (`packet_capabilities`); streams and datagrams
  have none yet.
