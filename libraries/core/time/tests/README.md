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

## time_system_clock_test, time_literals_refused

`tests/time_system_clock_test.cpp`: the system's clock between two readings of
`std::chrono::steady_clock`, a sleep that lasts at least until its end, and two until a
past time that do not stop.
`tests/time_literals_refused.cpp`: `1.5_s` and a number of hours beyond a duration's range
do not compile; case 0, whole ones in range, does.

## timer_heap_fuzz

`fuzz/timer_heap_fuzz.cpp`: the same model driven by the fuzzer's bytes, seeded from
`fuzz/corpus/` (random operations, ties, a descending fill with erases and a drain).
