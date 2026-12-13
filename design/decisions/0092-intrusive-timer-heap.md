# 0092: An intrusive timer heap; arming a timer cannot fail

- Status: proposed
- Date: 2026-12-13
- Phase: 13f
- Amends: [0015](0015-timer-architecture.md) (the heap) and
  [0016](0016-single-core-scheduling.md) (the executor's timer storage).

## Context
Decision 0015 made timer nodes intrusive but kept the index a bounded binary heap over
caller storage (`span<timer_node*>`, sized by `fixed_executor<N>`, 256 by default). When
the heap was full `executor::arm()` returned false, and every waiter had to survive that:

- findings P13B-C1 and P13B-C2 (phase 13b): retry loops whose wait could not be timed
  spun the single core (USB interrupt transfers back to back, the web app's counter dump
  ending for good);
- the stopped 13f item "Waits that still spin while the executor's timer heap is full"
  found more: a refused timer made DHCP's wait for T1 return at once, so the client
  renewed 2.3 million times in two virtual minutes, and the twin's work bound let it
  through because each renewal was a received frame;
- the machinery built to survive it: `executor::wait_timer_room` and its waiter queue,
  `io::backoff_until` and `io::pause_until`'s yield-once path, the deadline's "could
  not be armed" contract (`active()`, and a panic when nobody asked),
  `sleep_for`/`io::timer_service` completing with `no_buffer_space`,
  `exec::testing::heap_filler`, the `timer_arm_failures` and `timers_high_water`
  stats, and every web-app twin's `_exhausted_timer_heap` row.

A timer node already lives in its waiter's frame or operation state (a sleep awaiter, a
deadline, a driver's operation). Its storage exists exactly as long as the wait, so the
index needs nothing of its own if its links live in the node too.

## Alternatives
- **Keep the bounded heap** and its refusal machinery: every wait has two outcomes, and a
  missed one is a spin or a hang (three findings so far).
- **Grow the heap's storage from a pool**: needs a pool sized for the worst case anyway,
  or a refusal again when it is empty. No gain over intrusive links.
- **Hierarchical timing wheel** (the alternative 0015 named): O(1) insert and erase,
  intrusive lists in the slots. Costs: deadlines round to a tick (1.024 us here), so a
  timer fires up to a tick late; `next()` is the start of the next occupied slot, not the
  earliest deadline, so above level 0 a blocked loop wakes early to cascade; a fixed
  table of slot heads (9 levels of 64: 4.6 KiB on a 64-bit target) in every executor,
  the 64 KiB-RAM constrained profile included; and node 32 bytes (a slot index besides
  two links).
- **Intrusive pairing heap** (chosen): `timer_node` holds the deadline and three links
  (first child, next sibling, previous sibling or parent). O(1) insert and next deadline,
  amortized O(log n) erase and pop. Exact deadlines, no table, no capacity.

## Decision
- `time::timer_heap` is an intrusive pairing heap (two-pass merge, iterative so a child
  list of any length uses no stack). It keeps `insert`, `erase`, `next`, `pop_expired`,
  `size` and `empty`; `insert` returns nothing and cannot fail; `capacity` and
  `fixed_timer_heap` are gone. Equal deadlines pop in an order fixed by the sequence of
  operations, not by insertion: the binary heap did not promise insertion order either
  (its tests said "ties may come in any order"), so nothing relied on it.
- `exec::executor(clock)` takes no timer storage; `fixed_executor<N>` is removed.
  `arm()` returns nothing. A sleep completes with success or `canceled`; a deadline
  always arms, and has no `active()`.
- `io::timer_service` no longer requires `deadline::active()`. `io::pause_until` stays
  as the name of the wait after a failure: it returns the service's sleep awaiter with
  its result dropped (no coroutine frame), and `io::backoff_until`, which existed only
  for refused timers, is folded into it. The executor's `wait_timer_room`, the
  `heap_filler` test helper, the `timer_arm_failures` and `timers_high_water` stats and
  the twins' `_exhausted_timer_heap` rows are removed.
- No timer here outlives its waiter, so none needs a pool: every `exec::timer` found is
  a member of an awaiter, a deadline, an operation state or a long-lived driver/service
  object that disarms it in its destructor.
- The netstack's own per-connection timer index (`stack.hpp`, a heap of `uint16_t`
  connection indices sized to the connection table) is unchanged: it holds at most one
  entry per connection, so it cannot be full, and it costs 2 bytes a connection against
  24 for intrusive links.

## Consequences
- Every wait has one outcome: it waits. A retry loop needs only a timed wait after each
  failure (CLAUDE.md, "Failures are not timeouts"); nothing can make that wait return
  at once.
- `timer_node` grows from 16 to 32 bytes on 64-bit targets (from 16 to 24 bytes on the
  32-bit ones: an 8-byte deadline and three 4-byte links, padded to the deadline's
  alignment), paid by every awaiter or deadline that holds one; the executor's
  256-pointer storage (2 KiB on 64-bit, 1 KiB on 32-bit) is gone, and with it the
  executor's capacity bound on concurrent timers.
- Amortized, not worst-case, bounds: one pop after n inserts with no pop in between
  merges a list of n. Iterative, so it costs time, not stack.
- Revisit for the timing wheel if a workload with tens of thousands of live timers and
  a measured hot `pop` shows up (see Evidence: at 65536 live timers it is the faster).

## Evidence
`libraries/core/time/benchmarks/time_bench.cpp` (2026-12-13; the binary heap and the
wheel are reference copies in that file). The numbers, the machine and its load are in
`libraries/core/time/README.md` (Benchmarks). `timeouts` is the mix that matters: every
10 us the loop fires what is due and asks for the next deadline, then one operation
completes, erasing its timer if still armed and arming the next; 90% of deadlines are
10 to 60 s (cancelled long before they fire), 10% are 10 us to 1 ms. Tests:
`time_test` (`random operation sequences agree with a reference model`, `insert never
refuses`) and the `timer_heap_fuzz` target with its seeds.
