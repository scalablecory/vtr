# Changelog: executor

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased (phase 6c, milestone M1c)

- Stats `timers_high_water` and `timer_arm_failures`; `timer_capacity()`. A full timer heap is now visible instead of silent.
- `event_loop` and `run` take an optional `loop_config` as their second argument. Its `ready_budget` was a constant that no caller could change; a budget of 0 asserts.
- Fix: a coroutine destroyed after it was woken (its node posted to the ready queue) left the node in the queue inside freed memory, and the executor later resumed it. `executor::unpost` takes a node back. The sleep, yield, interrupt and scope-join awaiters call it in their destructors. `schedule_node` asserts it is not queued when destroyed, `post` asserts a node is not posted twice, and nodes are no longer copyable.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Interrupt lines with a waiter kept in a mask, so `poll()` does not scan every line; `armed_timers()`.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
