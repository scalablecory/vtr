# Changelog: executor

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed: `event_loop` sleeps after the first pass in which no source had anything and no
  task is ready. A task that ran or a timer that fired brought a second pass before, which
  found nothing. A polled source of your own must return true from `poll()` when it did
  anything that another source could see, and have a `next_deadline()` for what it puts
  off (decision 0016, amendment).
  Usage guide unchanged: it writes no source of its own.
- New: `turn`, one pass of `event_loop`, for a loop of your own: it says whether to go
  round again, by the same rule.
  Usage guide unchanged: its programs use the library's loops.
- New: `core_use.hpp`, how long a core without an operating system was busy: `core_watch`
  is kept where the core goes to sleep, and `shared_core_watch` can be asked by the
  others. `net-config`'s `watched_board` keeps one for each core of a board.
  Usage guide unchanged: a program asks its board.
- New: `exec::program` (`program.hpp`), for a program without a network whose loop other
  threads wake: `exec::run([](exec::program& here) { ... })`. `sync::mailbox` and
  `sync::workers` take it (decision 0283).
  Usage guide unchanged: sync's guide shows it, with what wakes it.
- New: `quiet_timer` (`quiet_timer.hpp`), for whoever writes a library that gives memory
  back after a pause: `run` waits for every other timer, and not for this one.
- Changed: `executor_cost` and its usage guide give the frame bytes with `VTR_ASYNC_FRAMES`
  (on in Linux's presets, `cmake/vtr.cmake`): each frame's header is 16 bytes larger.
- Fixed: `run(task, sources...)` ends when its task has ended also with Clang at `-O2`,
  which could loop for ever or crash. Clang had put the task's frame on the stack and lost
  what a source changed in it (`bug-reports/clang/002-elided-frame-tail-call`). The two
  forms with an executor are guarded in the same way.
  Usage guide unchanged: its programs call the same function.
- `task_scope` and `executor::deadline` have the member type `lives_on_network`, by which
  `net::run` refuses a program that returns one (decision 0261).
  Usage guide unchanged: nobody returns one in it.
- A program is its tasks (decision 0252). `run(launch)` (`this_machine.hpp`) and
  `run(machine, launch)` (`launch.hpp`) make the executor, run the task that `launch`
  returns, wait for all that it left, and give its result or throw what it threw.
  `with_scope` starts any number of tasks and cannot be left with one running.
  `when_any(calls)`, `first_answer(calls)` and `exec::when_all(calls)` hand each call its
  token and give results. Each takes the program's own token, and memory for its frames.
  What was there stays: `task_scope`, and `when_any` and `exec::when_all` over a source.
- `co_await exec::callback<int>(ex, stop, [&](auto done) { ... })` (`callback.hpp`) waits
  for something that calls back, or for the stop: `vtr::callback` with a token. A new
  example, `executor_gauge`, reads one under a time limit.
- `executor(clock)` takes a clock, or a machine that has one, without `time::clock_ref`.
- Known hazards (README): A limit, a race and a scope wait for a task that ignores its token.
- Known hazards (README): `run(launch)` does not return while a spawned service runs.
- Known hazards (README): A `run` that takes an executor and a task returns when the task
  does, not when every task has ended.
- The guide's programs are written with these. `executor_shop` is new: a limit and a race
  over real sockets, one source for Linux and Windows.
- `on_line.hpp` (decision 0246): `on_line`, a device with the interrupt line that it holds
  until it is served. It opens the line after each poll that followed an interrupt. A
  device whose `acknowledge()` returns its causes is told of the interrupt before the poll.
  Usage guide unchanged: the guides of `raspberry-pi` and `cadence` show it.
- `run.hpp`: `run` gives back the task's result, takes sources of which none can sleep,
  moves the time of simulated ones (`simulated_source`), and works without an executor. It
  allocates nothing (decision 0243). `event_loop.hpp`'s `run` refuses a simulated source,
  whose time it would leave standing.
- `basic_interrupt_source<Gate>`: an interrupt source whose `wait` opens its line when it
  goes to sleep, for a machine whose handler shuts lines (decision 0237).
  `interrupt_source` is the one that opens nothing, and is as it was. `interrupt_sink` is
  the part that a handler needs. New hazards: "A driver that waits for its line without
  serving the device never lets the core sleep", which panics under `VTR_DEBUG_CHECKS`,
  and "An interrupt may come with nothing to serve".
- `USAGE.md`, a guide with seven programs that ctest runs; `ticker` is gone, and
  `executor_launch` takes its place in the footprint gate.
- `run` throws `out_of_space` when there is no memory to start its task, and is no longer
  `noexcept`. It waited for ever for the task it had not started.
- `yield` ends the pass once the tasks that were ready before it have run, so timers and
  sources are looked at before its task's next turn. A 1 ms sleep beside one task that
  yields every 5 ms wakes after 9 ms, not 324. A lone task's yield costs a pass of the
  loop, and an executor is 8 bytes larger.
- The loop calls `stalled(live_tasks)` of a blocking source that has it when nothing is
  ready, no timer is armed and no source has a deadline. `sim::world` panics there.
- `set_stall_threshold` says that a task's first step is not timed.
- Known hazards (README): Many ready tasks hold up timers and I/O.
- Known hazards (README): A main task that nothing can wake never returns.
- Known hazards (README): Stall detection does not see a task's first step.
- Known hazards (README): A throw between a `task_scope`'s first spawn and its join panics.
- `executor::spawn` and `task_scope::spawn` return `bool`: false when the detached
  starter's frame was refused (decision 0124), the task destroyed unstarted. A test pins
  that both start the task to its first suspension before returning.

- `exec::when_all(io::cancel_source&, tasks...)` (`vtr/exec/when_all.hpp`): the first
  task to throw requests cancellation on the source; the join waits for every task and
  rethrows that exception. `when_any`'s and `exec::when_all`'s tasks, awaited at once,
  have their frames elided into the caller's under Clang (`coro`'s
  `VTR_CORO_AWAIT_ELIDABLE_ARGUMENT`).
- `event_loop` and `drain` are `noexcept` (decision 0096 item 6): the loop has no
  landing pad, and the unwinder it linked into every image goes (19 to 21 KB).
- Exceptions (decision 0096 items 6 and 16): a `task_scope` keeps its first child's
  exception, requests cancellation through its token, and `join` rethrows it once every
  child has ended; later ones are counted (`failures_dropped()`) and released. A
  `when_any` entry that throws ends the race; the exception is rethrown after all
  entries finish. An exception that leaves a task given to `spawn` (which takes an
  optional name) or `run` panics, naming the task and the type.
- Removed `executor::schedule()`, a second name for `yield()` with no callers.

- `drain`'s and `task_scope`'s comments say that `live_tasks` counts `executor::spawn`
  only: a scope's children are drained through a spawned owner that joins them, and a
  scope is otherwise joined, not drained (phase 13h A5; a test covers the owner case).

- Breaking (decision 0093): arming a timer cannot fail. The timer heap is intrusive
  (`time::timer_heap`), so `fixed_executor<N>` is gone: construct `executor(clock)`.
  `arm()` returns `void`; a sleep completes with success or `canceled`, never
  `no_buffer_space`; `deadline::active()`, `timer_capacity()`,
  `stats().timer_arm_failures` and `stats().timers_high_water` are removed, and so are
  `wait_timer_room`/`has_room_waiters` and `exec::testing::heap_filler`, added earlier in
  this release for a full heap (finding P13B-C1). The executor no longer holds the
  `span` of timer slots (2 KiB of the 256-slot default on 64-bit). New hazard (README):
  Timer operations are amortized O(log n), not worst-case.
- A timer is armed and disarmed only by its own executor (decision 0093). Disarming
  another executor's timer below its root now panics under `VTR_DEBUG_CHECKS`
  (`timer_owner_test`); its root, and arming a timer armed elsewhere, panicked already.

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
