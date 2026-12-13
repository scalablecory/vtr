# 0015: Timer architecture (interface)

- Status: accepted (implementation confirmed in phase 2); the heap amended by
  [0093](0093-intrusive-timer-heap.md) (proposed): an intrusive pairing heap, 32-byte
  nodes, no capacity
- Date: 2026-12-06
- Phase: 1
- Governs: `libraries/core/time/`

## Decision
- Time is `vtr::time::instant` and `duration`: signed 64-bit nanoseconds, freestanding,
  no `<chrono>`. Clocks are anything satisfying `vtr::time::clock` (`now()`).
- Timers are intrusive `timer_node`s (16 bytes) in a `timer_heap`: a bounded binary
  min-heap over caller storage. Callers use only `insert`, `erase`, `next` and
  `pop_expired`, so a hierarchical timing wheel can replace it if many-timer workloads
  (phase 7+) need O(1) insertion.

## Consequences
O(log n) per timer operation; for M1 (tens of timers) this is negligible.
