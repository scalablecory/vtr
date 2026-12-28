# Changelog: time

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `timer_heap::leave_out_one` and `count_one_again`: a node that `size()` does not count,
  for an executor's timers that nobody waits for.
  Usage guide unchanged: a program uses `timer_queue`, which counts all.
- `timer_queue::repeat(entry, every, now)`: due again at its next turn after `now`, in
  step, without the turns that were missed.
- A function that takes a `clock_ref` is called with the clock itself, a const one too:
  `egg_timer egg(clock, 30_ms)`. A clock that is made in the call does not compile.
- `text` (`text.hpp`): a duration to print, `2.500 ms` as `log` writes it, and from a minute
  on `26 min 30 s` (decision 0252). The library now needs `charconv`, for this header alone.
- `timer_queue<T>` (`timer_queue.hpp`): a `timer_heap` that gives back a `T`, shows its
  `first()`, and has an entry due at another time with `move`. `timer_heap` stays as it is,
  with a `first()` too.
- Lengths as they are said (decision 0252): `12_min`, `2_h`, `30_s`, `250_ms`, `10_us`,
  `50_ns`, whole numbers worked out by the compiler, after `using namespace vtr`; and
  `minutes()` and `hours()`. A literal with a fraction or beyond a duration's range does
  not compile. A program that has a `minutes()` or `hours()` of its own that takes a
  number, beside a `using namespace vtr::time`, has to drop it: its calls are ambiguous.
- `system_clock` (`system_clock.hpp`): the standard library's monotonic clock and a sleep
  on it, for Linux and Windows. The library has a source for it, which an image does not
  build.
- Breaking: a floating value makes and scales no duration. `seconds(0.5)`,
  `milliseconds(1.9)`, `seconds(1) * 0.5` and `/ 0.5` do not compile; their fraction was
  cut off in silence. Write `milliseconds(500)`, or `seconds(1) / 2`.
- Breaking: a `timer_node`, and what derives from it, is neither copied nor moved. The
  copy of an armed node had its links, and erasing it broke the list that the original was
  in.
- A usage guide (`USAGE.md`) and six examples whose output is tested.
- Known hazards, now in the README; the code is as it was:
  "A repeating timer can keep its loop busy." and "A single removal can be long."
- Passes its tests on Windows (decision 0210); the library is unchanged.
- Breaking (decision 0096 item 15): `clock` requires `now()` to be `noexcept`; its comment
  says reading a clock has no failure (moved from async-io's `timer.hpp`). Every clock in
  the tree already was; the no-OS platforms' clocks now run the clock contract on QEMU
  (`clock_contract_qemu`).
- Breaking (decision 0093): `timer_heap` is an intrusive pairing heap. Its links live in
  `timer_node` (32 bytes on 64-bit targets, 24 on 32-bit, from 16), so it takes no
  storage: `timer_heap()` has no arguments, `insert` returns nothing and cannot fail,
  and `fixed_timer_heap` and `capacity()` are gone. Inserting an armed node or erasing
  another heap's node panics. `timer_heap_fuzz` (a fuzz target with seeds) checks it
  against a sorted reference, as `time_test` does; the benchmark compares it with the
  binary heap it replaced and a timing wheel.
- `timer_heap::contains(node)`: whether a node is armed in this heap (a climb to its
  root). `erase` checks it under `VTR_DEBUG_CHECKS`, so erasing another heap's node
  panics in debug-checked builds, not only another heap's root.
- `vtr/time/tick_scale.hpp`: counter ticks to and from nanoseconds without 128-bit
  division, saturating (hal/x86_64's `tsc_scale`, now shared with the Arm generic timer;
  `to_tsc` is `to_ticks`).
- `tick_scale` on 32-bit targets (no `__int128`): the product is formed from 32-bit
  halves (`detail::mul_shift32_portable`), checked against the 128-bit one and in
  constant evaluation (decision 0038).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/core/` (decision 0024).
- Known hazards (README): a node destroyed while in the heap corrupts it.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- All `duration` and `instant` arithmetic saturates, as documented: `duration` sums, differences, products and quotients, the unit constructors, `instant - instant` and `instant` plus or minus a negative duration overflowed (undefined behaviour). `duration::min()` added.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
