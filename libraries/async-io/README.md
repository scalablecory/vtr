# async-io

Status: experimental (0.1.0). Freestanding, header-only. Contracts only: no backend, no
scheduler. Decision 0011.

## Public API
- `vtr/io/concepts.hpp`: `byte_stream`, `stream_listener`, `datagram_socket`,
  `packet_device`, `block_device`, `event_source`, `blocking_event_source`.
- `vtr/io/completion.hpp`, `error.hpp`, `address.hpp`: `completion<T>{status, buffer}`,
  `io::error`, `result<T>`, IPv4/MAC addresses.
- `vtr/io/cancel.hpp`: `cancel_source`, `cancel_token`, `cancel_registration`.
- `vtr/io/op_table.hpp`, `slot_awaiter.hpp`: backend-owned operation slots with
  generation IDs, and the awaiter implementing ownership, cancellation and abandonment for
  completion-based backends.
- `vtr/io/stream_util.hpp`: `write_all`.
- `vtr/io/testing/*.hpp`: contract suites (stream, datagram, packet, clock), used by every
  implementation's tests.

## Ownership and lifetime
An operation owns the lease passed to it until terminal completion and returns it in the
completion. Destroying a suspended awaiter abandons the operation; the backend keeps the
buffer until it is really done with it. Late completions for a freed and reused slot are
detected by generation and ignored.

## Cancellation
A `cancel_token` request makes the operation finish early with `error::canceled`; callbacks
only ask the backend to stop, they never resume coroutines. Cancellation is not reclamation.

## Concurrency
Single core; no atomics.

## Implementations
| Interface | Linux | No OS | Simulated |
|---|---|---|---|
| Stream | `uring` TCP | native TCP (`netstack`) | `simulation` stream |
| Datagram | `uring` UDP | native UDP (`netstack`) | `simulation` datagram |
| Packet device | `uring` TAP | `virtio` net | `simulation` port |
| Clock | `uring` monotonic clock | x86-64 TSC (platform) | `simulation` virtual clock |
| Memory provider | `allocators-hosted` | x86-64 UEFI (platform) | `simulation` faulty provider |
