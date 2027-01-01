# 0017: io_uring backend

- Status: accepted (first cut)
- Date: 2026-12-06
- Phase: 2
- Governs: `hal/linux/uring/`

## Context
The Linux compositions of M1 use io_uring for kernel sockets and for a TAP device. The
project rule forbids third-party runtime code (no liburing). The backend must satisfy the
async-io contracts (decision 0011) and be usable without the executor.

## Alternatives
- liburing: excluded by the from-scratch rule.
- epoll readiness backend: would need a second (readiness) adaptation of the completion
  contracts; io_uring fits them directly.
- Raw io_uring with the shared `op_table`/`slot_awaiter` machinery (chosen).

## Decision
- Raw `io_uring_setup/enter/register` syscalls, single mmap (FEAT_SINGLE_MMAP required),
  EXT_ARG waits (required), NODROP (required). Setup tries
  `SINGLE_ISSUER|DEFER_TASKRUN`, then `COOP_TASKRUN`, then none; SUBMIT_ALL and a CQ sized
  to twice the op table. Opcodes are probed with `IORING_REGISTER_PROBE`; missing required
  ops fail `init()` with `error::unsupported`. Multishot, provided and registered buffers
  wait for phase 7 behind the same probe.
- `user_data` is the packed `op_id` (slot index + generation); `~0` tags internal cancel
  SQEs. Stale CQEs for released slots are ignored by generation.
- Cancellation submits `ASYNC_CANCEL` by user_data; closing a descriptor submits
  `ASYNC_CANCEL` with `FD|ALL` and then closes. Buffers stay in the slot until the terminal
  CQE. A per-slot `on_terminal` hook runs first (commits received bytes, closes descriptors
  accepted by abandoned operations, accounts fire-and-forget transmits).
- The ring is an `io::blocking_event_source`: `poll()` reaps (and enters with GETEVENTS
  under DEFER_TASKRUN); `wait(deadline)` blocks with a relative timeout, and the same call
  submits. Since 2026-12-31 the first `poll()` after a `wait()` leaves new operations to
  that call; every other `poll()` submits them, as all did before.
- TAP transmit is fire-and-forget: the slot is abandoned at submission, with an in-flight
  cap (default 128) and drop counters.
- Destroying the ring cancels everything outstanding and waits for terminal completions.

## Consequences
- One ring per thread; no locking. Socket setup (socket/bind/listen/setsockopt) stays
  synchronous.
- Kernels without EXT_ARG (< 5.11) are unsupported.

## Evidence
Kernel 7.0 on the development machine: setup flags `0x3088`
(SUBMIT_ALL|CQSIZE|SINGLE_ISSUER|DEFER_TASKRUN), all features. `uring_test` passes the
stream, datagram and clock contracts over loopback; `uring_tap_netns` passes the packet
contract on a TAP inside a user+network namespace; echo examples tested from Python.
