# sync

Status: experimental (0.1.0).

Asynchronous synchronization for one core: `event`, `semaphore`, `mutex` (may be held across
`co_await`) and bounded `channel<T, N>`, in `vtr/sync/sync.hpp`.

## Targets and profiles
Header-only, portable; depends only on `executor`. Freestanding-clean.

## Ownership and lifetime
Waiters are intrusive nodes in the awaiting frames; destroying a waiting coroutine removes
its node. A channel owns queued values; destroying it destroys them.

## Cancellation
Every wait takes an `io::cancel_token`. A canceled semaphore wait acquires nothing; a
canceled channel receive returns `nullopt`, a canceled send returns `error::canceled`.

## Locality and concurrency
Single core, no atomics. Wakeups are posted to the executor in FIFO order; signaling is
safe from any callback on the owning core, never from interrupt context (use
`exec::interrupt_source`).

## Allocation
None. Channel storage is inline (`N` slots).

## Pay-for-use
Header-only; unused primitives cost nothing.

## Verification
`tests/sync_test.cpp`: a multi-producer channel pipeline with timers run deterministically
under simulation (identical trace hashes for a seed), mutex exclusion across suspensions,
cancellation of event and semaphore waits.
