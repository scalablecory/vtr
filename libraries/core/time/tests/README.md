# time tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/core/time/tests/mutations.json`); the
debug check in `erase` is killed by the executor's `timer_owner_test`.

## time_test

`tests/time_test.cpp`: arithmetic and saturation, heap order, erase, expiry against
`now`.

- 100,000 nodes inserted in descending and ascending order, the root and every other
  node erased, all popped in order with no recursion ("insert never refuses").
- 400 random sequences of arm, disarm, pop and drain checked after every operation
  against a sorted reference (size, `next()`, `armed()` of every node, pop order:
  "random operation sequences agree with a reference model", `tests/heap_model.hpp`).
- Erasing an unarmed node or another heap's node panics.
- Each literal against its function, `minutes()` and `hours()` at the ends of their range.

## time_queue_test

`tests/time_queue_test.cpp`: `timer_queue` with an entry whose node is not its first base,
so that a cast that ignores the difference fails, and with one that is defined after the
queue; `move` earlier and later, of the first entry and of others, and its panic for one
that is in no queue; `repeat` on time, late, early and at the ends of time, of an entry
that is in the queue and one that is out, and its panic for no time between the turns.
`text` at the last value below each unit and the first in it, with zeros in the decimals,
negative, and for the shortest and the longest duration, which fit exactly.

## time_system_clock_test, time_literals_refused

`tests/time_system_clock_test.cpp`: the system's clock between two readings of
`std::chrono::steady_clock`, a sleep that lasts at least until its end, and two until a
past time that do not stop.
`tests/time_literals_refused.cpp`: `1.5_s` and a number of hours beyond a duration's range
do not compile; case 0, whole ones in range, does.

## timer_heap_fuzz

`fuzz/timer_heap_fuzz.cpp`: the same model driven by the fuzzer's bytes, seeded from
`fuzz/corpus/` (random operations, ties, a descending fill with erases and a drain).
