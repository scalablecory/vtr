# Changelog: executor

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `executor::wait_timer_room(token)`: suspends until the timer heap has a free slot (a
  timer fired or was disarmed wakes the first waiter; a woken waiter destroyed before it
  ran passes the wake on), or cancellation; `has_room_waiters()`. The wake source of
  `io::backoff_until` (finding P13B-C1). The executor holds one queue head more.
- `exec::testing::heap_filler` (`<vtr/exec/testing/heap_filler.hpp>`, tests only): keeps
  the timer heap full until an instant, taking each slot a timer frees before tasks run,
  so a test can make every wait be refused.

- `interrupt_source` keeps its pending lines in `interrupt_word`, the widest word whose
  atomics are always lock-free: 64 lines on 64-bit targets as before, 32 on a 32-bit core
  such as Cortex-M (decision 0038).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/io/` (decision 0024).
- Known hazards (README): a full timer heap fails sleeps; `run` returns when its task does, not when every task has ended.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- `exec::drain`: runs the loop until no spawned task is live, for shutdown after the stop. Destroying an executor with a timer still armed is an assertion (that timer's task would disarm into freed memory).
- `task_scope`: a child spawned after the joiner was woken no longer posts it twice or lets `join()` return early; a joiner destroyed while waiting is unregistered.

- Stat `timers_armed`: timer-heap insertions, so a user can count what its deadlines cost.

- A `deadline` that could not be armed and whose `active()` was never asked panics when destroyed (the io::timer_service contract); an armed one need not be asked.
- `interrupt_source::raise` panics on a line past `max_lines` (the shift was undefined). `poll()` loads the pending word before exchanging it, so a pass with nothing raised takes no locked instruction.
- Posting a node twice panics (`post`), and `unpost` takes back a node whose coroutine is destroyed before it runs.

- Stats `timers_high_water` and `timer_arm_failures`; `timer_capacity()`. A full timer heap is now visible instead of silent.
- `event_loop` and `run` take an optional `loop_config` as their second argument. Its `ready_budget` was a constant that no caller could change; a budget of 0 asserts.
- Fix: a coroutine destroyed after it was woken (its node posted to the ready queue) left the node in the queue inside freed memory, and the executor later resumed it. `executor::unpost` takes a node back. The sleep, yield, interrupt and scope-join awaiters call it in their destructors. `schedule_node` asserts it is not queued when destroyed, `post` asserts a node is not posted twice, and nodes are no longer copyable.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Interrupt lines with a waiter kept in a mask, so `poll()` does not scan every line; `armed_timers()`.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
