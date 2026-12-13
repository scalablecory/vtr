# time

Status: preview (0.4.0).

Names: target `vtr::time`, include `<vtr/time/...>`, namespace `vtr::time`; in `core`,
not the `time` area (`libraries/time/`, the timekeeping algorithms; decision 0035).

Monotonic time for every profile (decision 0015): `vtr::time::duration` and `instant`
(signed nanoseconds, no `<chrono>`, freestanding), the `clock` concept, `clock_ref` for
untemplated code, and `timer_heap`, an intrusive pairing heap of timer nodes whose links
live in the nodes, so it has no storage and no capacity: `insert` cannot fail
(decision 0093).
`tick_scale.hpp` converts hardware counter ticks (the TSC, the Arm generic timer) to and
from nanoseconds with 128-bit multiplies and no division, saturating (tested by
`tsc_math_test`).

Clocks live with their environment: Linux `CLOCK_MONOTONIC` in `uring`, the TSC clock in
the x86-64 platform, the virtual clock in `simulation`. All pass the clock contract in
`async-io` (`vtr/io/testing/clock_contract.hpp`). Example: `examples/time_example.cpp`.

Untrusted input: none
Footprint gate: `time_footprint`

## Ownership and lifetime

The heap never owns nodes; a node must be erased before it is destroyed. Its links are
in the nodes (`timer_node`: the deadline and three pointers, 32 bytes on 64-bit targets
and 24 on 32-bit ones, from 16), and the heap is a root pointer and a count, so nothing
allocates and nothing can be full. Inserting an armed node, or erasing an unarmed node
or another heap's root, panics (`VTR_ASSERT`); erasing any other node of another heap
panics only under `VTR_DEBUG_CHECKS`, where `erase` climbs to the node's root
(`contains`, up to O(n)). Single owner, no synchronization: a heap and its nodes are
touched by one executor on one core (decision 0093). Arithmetic on `duration` and `instant`
saturates instead of overflowing (`instant::max()` is "never"). Header-only.

## Limits and frames
A `timer_heap` holds any number of nodes. `insert` and `next` are O(1); `erase` and
`pop_expired` are amortized O(log n), and one of them after n inserts with no removal
merges a list of n (iteratively: time, never stack). Equal deadlines pop in an order
fixed by the sequence of operations, not necessarily insertion order (the binary heap
did not promise it either). `duration` and `instant` are signed 64-bit nanoseconds (about 292 years either way),
saturating at the ends. No coroutines, no frames, no allocation.

## Known hazards
- **A node destroyed while in the heap corrupts it.** The heap does not own its nodes;
  owners erase them first (the executor's timers do, in their destructors).

## Not supported

- Wall-clock (calendar) time and time zones: compositions with a wall clock supply it
  separately (the HTTP `Date` header, decision 0022).
- Leap seconds and clock slewing.
- Durations finer than a nanosecond or longer than about 292 years.

## Verification

- `tests/time_test.cpp`: arithmetic and saturation, heap order, erase, expiry against
  `now`; 100,000 nodes inserted in descending and ascending order, the root and every
  other node erased, all popped in order with no recursion ("insert never refuses");
  400 random sequences of arm, disarm, pop and drain checked after every operation
  against a sorted reference (size, `next()`, `armed()` of every node, pop order:
  "random operation sequences agree with a reference model", `tests/heap_model.hpp`);
  erasing an unarmed node or another heap's node panics.
- `fuzz/timer_heap_fuzz.cpp` (`timer_heap_fuzz`): the same model driven by the fuzzer's
  bytes, seeded from `fuzz/corpus/` (random operations, ties, a descending fill with
  erases and a drain).
- Mutations of `timer_heap.hpp` (`tools/mutate.py`, linux-gcc, 2026-12-13), each
  `[killed]` by `time_test`: a non-first child unlinked as a first child (`if
  (n.prev_->child_ == &n)` made never true); the next sibling's back link not updated
  on erase; the second merge pass dropping the subtrees it should fold (`r = pairs`);
  `link` keeping the later deadline on top; the root's self link not set (`armed()`
  false for the root); `erase`'s check for another heap's root removed; the first
  merge pass stopping after one pair; `contains` answering true for any root
  (`return c != nullptr`, the "contains() finds every node of its heap" case). The
  debug check in `erase` is killed by `timer_owner_test` (executor).
- The clock contract runs against each clock in its own library (`uring`, the platform's
  TSC math test, `simulation`).

## Benchmarks

2026-12-13, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20.1.2
optimized (linux-clang), median of 5 runs at a 1-minute load average of 4.7 to 7.9 (the
machine is shared; a first run at a load of 9 to 18 gave the same numbers within 7%).
Reproduce with `tools/bench/collect.py time_bench`.

The pairing heap (`timer_heap`) against the two structures decision 0093 weighed, both
reference copies in `benchmarks/time_bench.cpp`: the bounded binary heap it replaced
and a hierarchical timing wheel (9 levels of 64 slots, 1.024 us ticks, cascading).
"insert+pop" re-arms a random one of 1024 nodes with a random deadline each step, then
pops them all. "timeouts" is the executor's pattern: every armed before the first step;
each step the clock moves 10 us, what is due fires, `next()` is read, and one operation
completes, its timer erased if still armed and armed again; 90% of deadlines are 10 to
60 s (cancelled long before they fire), 10% are 10 us to 1 ms (most fire). A step's
cost includes the generator and the loop. A probe checked that all three fire the same
timers, none early and none later than a step (and a tick for the wheel), on 2 million
steps at each size.

| Benchmark | timer heap (pairing) | binary heap (old) | timing wheel |
|---|---|---|---|
| insert+pop (1024 live), ns/op | 26.7 | 37.4 | 15.1 |
| timeouts, 90% cancelled (16 live), ns/step | 43.5 | 51.0 | 54.3 |
| timeouts, 90% cancelled (1024 live), ns/step | 66.5 | 60.3 | 50.7 |
| timeouts, 90% cancelled (65536 live), ns/step | 102.5 | 100.5 | 63.2 |

At the sizes the compositions run (tens to a few hundred timers) the pairing heap is the
fastest of the three or within 10% of the binary heap; the wheel is faster from about a
thousand live timers (24% at 1024, 38% at 65536) at the costs decision 0093 lists.
