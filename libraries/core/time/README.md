# time

Status: preview (0.4.0). Decisions 0015, 0093, 0252.

Names: target `vtr::time`, include `<vtr/time/...>`, namespace `vtr::time`; in `core`,
not the `time` area (`libraries/time/`, the timekeeping algorithms; decision 0035).

Monotonic time for every profile: lengths, moments, clocks and the queue of what is due
next. It is not the date: there is no calendar and no time zone. Freestanding, no
allocation, and no `<chrono>` in a header; one source, the system's clock, is built for
programs with a hosted standard library only. [USAGE.md](USAGE.md) shows it in use.

- `duration` and `instant`, signed nanoseconds that saturate instead of overflowing;
- lengths as they are said, `12_min` and `250_ms`, checked by the compiler;
- the system's monotonic clock on Linux and Windows;
- the `clock` concept, and `clock_ref` for code that is not a template;
- a length's text, `2.500 ms` or `26 min 30 s`, to print;
- a timer queue whose links live in its nodes, so inserting cannot fail and there is no
  capacity, and which knows the type of what it holds;
- a hardware counter's ticks to and from nanoseconds, without a division.

Clocks live with their environment: Linux `CLOCK_MONOTONIC` in `uring`, each no-OS
platform's (the TSC, the Arm generic timer, the RV32 machine timer, the Cortex-M board
timer), the virtual clock in `simulation`. All pass the clock contract in `async-io`
(`vtr/io/testing/clock_contract.hpp`). Reading a clock has no failure: `clock` requires
`now()` to be `noexcept` (decision 0096 items 4 and 15).

Examples: `examples/time_example.cpp` (an egg timer on the system's clock),
`examples/time_kitchen.cpp` (a timer queue), `examples/time_blink.cpp` (a timer that
repeats), `examples/time_board.cpp` (a hardware counter), `examples/time_never.cpp` (the
ends of time) and `examples/time_egg_test.cpp` (a test with a clock set by hand).

Untrusted input: none.
Footprint gate: `time_footprint`.

## Files

- `include/vtr/time/time.hpp`: `duration`, `instant`, `clock`, `clock_ref`, and the
  literals `_ns _us _ms _s _min _h`, seen after `using namespace vtr`.
- `include/vtr/time/system_clock.hpp`: `system_clock`, for Linux and Windows.
- `include/vtr/time/text.hpp`: `text`, a duration to print.
- `include/vtr/time/timer_queue.hpp`: `timer_queue<T>`, a `timer_heap` that gives a `T`.
- `include/vtr/time/timer_heap.hpp`: `timer_heap` and `timer_node`.
- `include/vtr/time/tick_scale.hpp`: `tick_scale`.
- `src/system_clock.cpp`: the clock and its sleep, the only source.

## Ownership, cancellation, allocation

The heap never owns nodes; a node must be erased before it is destroyed. Its links are in
the nodes (`timer_node`: the deadline and three pointers, 32 bytes on 64-bit targets and
24 on 32-bit ones, from 16), and the heap is a root pointer and a count, so nothing
allocates and nothing can be full. Inserting an armed node, or erasing an unarmed node or
another heap's root, panics (`VTR_ASSERT`); erasing any other node of another heap panics
only under `VTR_DEBUG_CHECKS`, where `erase` climbs to the node's root (`contains`, up to
O(n)). Single owner, no synchronization: a heap and its nodes are touched by one executor
on one core (decision 0093). Arithmetic on `duration` and `instant` saturates instead of
overflowing (`instant::max()` is "never"). `system_clock` has no state, and any thread may
use it; its `sleep_until` stops the calling thread.

## Limits and frames
A `text` is 32 bytes on 64-bit targets, and holds the longest there is. A `timer_heap`
holds any number of nodes, and a `timer_queue<T>` is one, of the same size. `insert`,
`first` and `next` are O(1); `erase` and `pop_expired` are amortized O(log n), and one of
them after n inserts with no removal merges a list of n (iteratively: time, never stack).
Equal deadlines pop in an order fixed by the sequence of operations, not necessarily
insertion order (the binary heap did not promise it either). `duration` and `instant` are
signed 64-bit nanoseconds (about 292 years either way), saturating at the ends.
`tick_scale::from_hz` takes 1 Hz to 100 GHz, and a count that does not wrap. No
coroutines, no frames, no allocation.

## Known hazards
- **A node destroyed while in the heap corrupts it.** The heap does not own its nodes;
  owners erase them first (the executor's timers do, in their destructors). A node cannot
  be copied or moved, so a container that would move it does not compile.
- **A repeating timer can keep its loop busy.** One set again by hand to a time not later
  than `now` comes out of the same `pop_expired` loop again, and one set from its old time
  comes out once for each missed turn. `timer_queue::repeat` does neither.
- **A single removal can be long.** After n inserts with no removal, one merges a list of
  n: milliseconds for a million nodes.

## Not supported

- Wall-clock (calendar) time and time zones: compositions with a wall clock supply it
  separately (the HTTP `Date` header, decision 0022).
- Leap seconds and clock slewing.
- Durations finer than a nanosecond or longer than about 292 years.

## Verification

- `time_test`: duration and instant arithmetic and saturation, and whole numbers of any
  type taken where floating ones are refused; the heap's order, erase and expiry, 100,000
  nodes with no recursion, and random operation sequences against a sorted reference model
  (`tests/heap_model.hpp`); a node left out of the count; nodes that cannot be copied or
  moved; the panics on misuse.
- `time_queue_test` (11 cases): the queue's first, its order after a move, the turns of a
  timer that repeats, and the type it gives back; a duration's text on both sides of each
  unit and at the ends of time.
- `time_system_clock_test` (2 cases): it tells `steady_clock`'s time and sleeps as asked.
- `time_literals_refused_0` to `_2`: a literal with a fraction, and one too long for a
  duration, do not compile, and the message says so.
- `timer_heap_fuzz`: the same model driven by the fuzzer's bytes.
- `tsc_math_test` (`hal/x86_64`): `tick_scale`'s conversions.
- The examples' output, compared line for line.
- The clock contract runs against each clock: `uring`'s and `simulation`'s in their
  tests, each no-OS platform's in `clock_contract_qemu` (`tests/freestanding/`, on every
  no-OS preset). `time_test` checks that a clock whose `now()` may throw is not a
  `clock`.

Per-test evidence is in `tests/README.md`; the mutation specs, each killed, are in
`tests/mutations.json`.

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
