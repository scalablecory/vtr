# Changelog: sync

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased (phase 6c, milestone M1c)

- Fix: `channel::send` lost values. A new sender could take the slot a woken sender was woken for, which then failed with `no_buffer_space` and dropped its value; receivers had the same race (a woken receiver got `nullopt`). Waiters are now served by handoff in FIFO order; `send` fails only with `closed` or `canceled`. `wait_list::wake_one` returns the woken waiter.
- Fix: a waiter destroyed after it was woken and before it ran left its node in the executor's ready queue. A semaphore unit or a channel value handed to it was also lost. Its node is now taken back. The unit passes to the next waiter or back to the count. The value goes to the next receiver or back to the front of the channel; if the channel has filled since, the value is dropped.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
