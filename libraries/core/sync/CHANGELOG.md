# Changelog: sync

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- A usage guide (`USAGE.md`) and six examples whose output is tested, on a simulated clock
  but for the one with threads. The old `sync_example` only exercised what `sync_test`
  covers.
- Known hazards, now in the README; the code is as it was:
  "A lock without a name ends at once."
  "A primitive must outlive the tasks it has woken."
  "`try_send` is `false` for a full channel and for a closed one"
- The model checker moved from `tests/` to the test harness, `vtr/testing/model.hpp`, for
  every component's tests, in namespace `vtr::testing::model`. New: `spin_pause()` for a
  loop that waits, so a spin lock can be under test, and threads that wait on each other
  are a violation; `fetch_add`, `fetch_sub` and the two-order `compare_exchange_weak`.
- `wait_list::waiter_type`, so code that may not name `sync` (the `http` pipelined client,
  decision 0052) can be generic over it.
- `mpsc_ring::try_push_with(fill)`: a producer default-initializes the value in the cell
  it claimed and fills it there (review P9D-13: the multiqueue example copied each
  1,514-byte frame cell twice).
- `mpsc_ring` takes a cell layout: `cell_layout::padded` gives each cell a cache line
  (15% less per message with two contending producers; README); `packed`, the default,
  is the layout as before. `wake_flag`'s fences are proved by the model's TSO mode, and
  the threaded tests run on linux-aarch64.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): single core only (sync.hpp); an mpsc producer preempted mid-push delays the consumer; the model checker is bounded (and `wake_flag`'s fences are untested); no deadlock detection.

- `vtr/sync/rings.hpp` (decision 0029): `spsc_ring`, `mpsc_ring` and `wake_flag` for cross-core messages and targeted wakeups, with an atomics policy; a model checker in the tests, a preemption-bounded interleaving checker run over the real code.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- Fix: `channel::send` lost values. A new sender could take the slot a woken sender was woken for, which then failed with `no_buffer_space` and dropped its value; receivers had the same race (a woken receiver got `nullopt`). Waiters are now served by handoff in FIFO order; `send` fails only with `closed` or `canceled`. `wait_list::wake_one` returns the woken waiter.
- Fix: a waiter destroyed after it was woken and before it ran left its node in the executor's ready queue. A semaphore unit or a channel value handed to it was also lost. Its node is now taken back. The unit passes to the next waiter or back to the count. The value goes to the next receiver or back to the front of the channel; if the channel has filled since, the value is dropped.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
