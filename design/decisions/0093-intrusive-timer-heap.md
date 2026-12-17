# 0093: An intrusive timer heap; arming a timer cannot fail

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-13
- Phase: 13f
- Amends: [0015](0015-timer-architecture.md) (the heap) and
  [0016](0016-single-core-scheduling.md) (the executor's timer storage).
- Governs: `examples/`, `hal/`, `libraries/`, `platforms/`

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
- A timer node is armed and disarmed only by its own executor, on that executor's core.
  Its links point into one heap, which has no lock (decision 0016: no atomics on the
  single core; decision 0037: nothing crosses cores but the handoff queues), so a
  cross-core or cross-executor arm or disarm corrupts both heaps. Another core asks the
  owner to arm or cancel, through a cancel source or a posted message. What is checked:
  - arming a node that is armed (in any heap) panics in every build (`insert`);
  - disarming another heap's root panics in every build (`erase`, a pointer compare);
  - disarming any other node of another heap panics under `VTR_DEBUG_CHECKS`: `erase`
    climbs the node's links to its root (`timer_heap::contains`), which costs up to the
    heap's size, so it is a debug check (`timer_owner_test` builds with it).
  - Not checked: the owning executor's `arm` or `disarm` called from another core on a
    node not yet in any heap, or on its own heap. The portable executor knows no core
    identity. That case is a plain data race, which TSan would report on a hosted
    build (untested: no test arms across threads), and a platform that wants it
    checked compares its core index in the composition.

## Consequences
- Every wait has one outcome: it waits. A retry loop needs only a timed wait after each
  failure (CLAUDE.md, "Failures are not timeouts"); nothing can make that wait return
  at once.
- `timer_node` grows from 16 to 32 bytes on 64-bit targets (from 16 to 24 bytes on the
  32-bit ones: an 8-byte deadline and three 4-byte links, padded to the deadline's
  alignment), paid by every awaiter or deadline that holds one; the executor's
  256-pointer storage (2 KiB on 64-bit, 1 KiB on 32-bit) is gone, and with it the
  executor's capacity bound on concurrent timers.
- Code size (2026-12-13, kvm-x86_64 `web_app_uefi.elf`, main at the time against this
  change, `size -A`): `.text` 279,878 to 275,670 bytes (4.2 KB less: the refusal paths,
  `backoff_until`, the room waiters and the frame of `pause_until` are gone), `.rodata`
  18,224 to 17,968, `.data` 3,688 to 3,656, `.bss` unchanged; the `.efi` 308,736 to
  304,128 bytes.
- Amortized, not worst-case, bounds: one pop after n inserts with no pop in between
  merges a list of n. Iterative, so it costs time, not stack.
- Speed (Evidence): on the mostly-cancelled timeout mix the pairing heap is the fastest
  of the three at 16 live timers (43.5 ns a step against 51.0 for the binary heap and
  54.3 for the wheel), 10% slower than the binary heap at 1024 (66.5 against 60.3) and
  even at 65536 (102.5 against 100.5); on insert+pop it is 29% faster than the binary
  heap. The wheel is faster from about a thousand live timers (50.7 at 1024, 63.2 at
  65536). The compositions run tens to a few hundred timers.
- Revisit for the timing wheel if a workload with thousands of live timers and a
  measured hot timer path shows up, weighing its tick rounding, early wakeups and slot
  table against the 24 to 38% it saves there.

## Evidence
`libraries/core/time/benchmarks/time_bench.cpp` (2026-12-13; the binary heap and the
wheel are reference copies in that file, checked by a probe to fire the same timers as
the pairing heap). The numbers, the machine and its load are in
`libraries/core/time/README.md` (Benchmarks). `timeouts` is the mix that matters: every
10 us the loop fires what is due and asks for the next deadline, then one operation
completes, erasing its timer if still armed and arming the next; 90% of deadlines are
10 to 60 s (cancelled long before they fire), 10% are 10 us to 1 ms. Tests:
`time_test` (`random operation sequences agree with a reference model`, `insert never
refuses`) and the `timer_heap_fuzz` target with its seeds.
