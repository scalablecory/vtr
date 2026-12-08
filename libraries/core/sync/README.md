# sync

Status: preview (0.3.0).

Asynchronous synchronization for one core: `event`, `semaphore`, `mutex` (may be held across
`co_await`) and bounded `channel<T, N>`, in `vtr/sync/sync.hpp`.

Example: `examples/sync_example.cpp` (a producer and a consumer over a bounded channel).

Untrusted input: none
Footprint gate: `sync_footprint`

## Targets and profiles
Header-only, portable; depends only on `executor`. Freestanding-clean.

## Ownership and lifetime
Waiters are intrusive nodes in the awaiting frames; destroying a waiting coroutine removes
its node, from the wait list or, if it was already woken, from the executor's ready
queue. A semaphore unit handed to such a waiter goes to the next waiter. A channel value
handed to it goes to the next receiver or back to the front of the channel. A channel owns
queued values; destroying it destroys them.

## Cancellation
Every wait takes an `io::cancel_token`. A canceled semaphore wait acquires nothing; a
canceled channel receive returns `nullopt`, a canceled send returns `error::canceled`.

## Locality and concurrency
Single core, no atomics. Wakeups are posted to the executor in FIFO order; signaling is
safe from any callback on the owning core, never from interrupt context (use
`exec::interrupt_source`). Semaphore units and channel values are handed to the woken
waiter before it runs, so a later caller (`try_acquire`, `try_send`, `try_receive` or a
new awaiter) cannot take them: a woken waiter always gets what it was woken for, and
waiters are served in arrival order.

## Allocation
None. Channel storage is inline (`N` slots).

Fixed limits: a `channel<T, N>` holds N values; waiters are intrusive (no limit, no
storage). No coroutines: waits are awaiters and take no frames.

## Known hazards
- **Single core only.** No primitive here is safe across cores or from an interrupt
  handler; they rely on the executor running one task at a time (phase 7 adds the
  cross-core forms).
- **No deadlock detection.** A `mutex` may be held across suspension, so two tasks that
  take two mutexes in opposite orders, or a holder that waits on a task waiting for its
  mutex, wait forever; nothing reports it. Take mutexes in one order.

## Pay-for-use
Header-only; unused primitives cost nothing.

## Not supported

- Synchronization across cores or with interrupt handlers (single core; interrupts hand
  off through `exec::interrupt_source`).
- Reader-writer locks, condition variables, unbounded channels.

## Verification
`tests/sync_test.cpp`: a multi-producer channel pipeline with timers run deterministically
under simulation (identical trace hashes for a seed), mutex exclusion across suspensions,
cancellation of event and semaphore waits, channel handoff against a barging sender and a
barging receiver, and queued senders failing on cancel and close.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py sync_bench`.

| Benchmark | ns/op |
|---|---|
| channel try_send and try_receive | 5.2 |
| semaphore try_acquire and release | 2.7 |
