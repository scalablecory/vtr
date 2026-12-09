# time

Status: preview (0.4.0).

Names: target `vtr::time`, include `<vtr/time/...>`, namespace `vtr::time`; in `core`,
not the `time` area (`libraries/time/`, the timekeeping algorithms; decision 0035).

Monotonic time for every profile (decision 0015): `vtr::time::duration` and `instant`
(signed nanoseconds, no `<chrono>`, freestanding), the `clock` concept, `clock_ref` for
untemplated code, and `timer_heap`, a bounded intrusive min-heap of timer nodes.
`tick_scale.hpp` converts hardware counter ticks (the TSC, the Arm generic timer) to and
from nanoseconds with 128-bit multiplies and no division, saturating (tested by
`tsc_math_test`).

Clocks live with their environment: Linux `CLOCK_MONOTONIC` in `uring`, the TSC clock in
the x86-64 platform, the virtual clock in `simulation`. All pass the clock contract in
`async-io` (`vtr/io/testing/clock_contract.hpp`). Example: `examples/time_example.cpp`.

Untrusted input: none
Footprint gate: `time_footprint`

## Ownership and lifetime

The heap never owns nodes; a node must be erased before it is destroyed. Capacity is the
storage span given at construction; `insert` returns false when full, and nothing
allocates. Single owner, no synchronization. Arithmetic on `duration` and `instant`
saturates instead of overflowing (`instant::max()` is "never"). Header-only.

## Limits and frames
A `timer_heap` holds as many nodes as its storage span (`insert` fails when full).
`duration` and `instant` are signed 64-bit nanoseconds (about 292 years either way),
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

- `tests/time_test.cpp`: arithmetic and saturation, heap order, erase and bounds,
  expiry against `now`.
- The clock contract runs against each clock in its own library (`uring`, the platform's
  TSC math test, `simulation`).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py time_bench`.

| Benchmark | ns/op |
|---|---|
| timer heap insert+pop (1024 live) | 34.9 |
