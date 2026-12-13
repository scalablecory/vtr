# executor

Status: preview (0.4.0). Single core per executor; multicore runs one per core (decisions 0016, 0029).

Names: target `vtr::executor`, include `<vtr/exec/...>`, namespace `vtr::exec` (decision 0035).

Cooperative coroutine execution for one core. The executor runs ready tasks and timers
and does no I/O itself; an event loop drives it together with I/O sources (an io_uring
ring, a platform's devices, the simulator) and idles in the one blocking source. No
atomics or locks, except the interrupt handoff.

- a FIFO ready queue and a bounded timer heap, with sleeps and deadlines, and a wait for
  room in a full heap (`wait_timer_room`: woken, one waiter per slot, when a timer fires
  or is disarmed);
- the run loop with bounded budgets and race-free idle;
- structured concurrency: task scopes and races;
- the interrupt-safe completion handoff from handlers to tasks;
- for tests, `exec::testing::heap_filler` (`<vtr/exec/testing/heap_filler.hpp>`): a run
  loop calls its `pass()` after `fire_timers()`, and it takes every slot a timer frees
  until its instant, so each task's next wait is refused (how the drivers' tests prove a
  full heap is not a spin).

Untrusted input: none
Footprint gate: `executor_footprint`

## Files

- `include/vtr/exec/executor.hpp`: `executor`, `fixed_executor<N>`, schedule nodes,
  timers, sleeps, `deadline`, `spawn`, stall detection and statistics.
- `include/vtr/exec/testing/heap_filler.hpp`: `testing::heap_filler`, a test helper that
  keeps the timer heap full (every freed slot retaken before a task runs).
- `include/vtr/exec/event_loop.hpp`: `run`, `drain`, `event_loop` and `loop_config`.
- `include/vtr/exec/scope.hpp`: `task_scope`.
- `include/vtr/exec/when_any.hpp`: `when_any`, a race over a cancel source.
- `include/vtr/exec/interrupt.hpp`: `interrupt_source`, the one place the single-core
  profile uses atomics.

## Targets and profiles
Header-only, portable: hosted, freestanding (compiled in the native probe) and simulated.

## Public API
- `vtr/exec/executor.hpp`: `executor` / `fixed_executor<N>` (ready queue, timer heap of N),
  `post`, `run_ready(budget)`, `yield()`, `sleep_for/sleep_until(…, token)`, `deadline`
  (cancels a source at an instant), `spawn`, stall detection, `stats()`.
- `vtr/exec/event_loop.hpp`: `run(ex, [loop_config,] task, blocking_source,
  polled_sources...)`. `loop_config::ready_budget` (default 64) is the number of
  resumptions between I/O polls. `drain(ex, blocking_source, polled_sources...)` runs the
  loop until no spawned task is live (shutdown, after the stop).
- `vtr/exec/scope.hpp`: `task_scope` (spawn, cancel, join).
- `vtr/exec/when_any.hpp`: structured race over a cancel source.
- `vtr/exec/interrupt.hpp`: `interrupt_source`, the interrupt-safe handoff.
- Example: `examples/ticker.cpp`. Benchmark: `benchmarks/executor_bench.cpp`.

## Ownership and lifetime
Schedule nodes and timers live in the awaiting frames. Destroying a sleeping task disarms
its timer. Destroying a task that was woken but has not yet run takes its node back out of
the ready queue (`executor::unpost`). A schedule node destroyed while queued, or posted
twice, panics. Spawned tasks own themselves; scopes must be joined before they are destroyed.

## Cancellation
Sleeps, interrupt waits and scope members take `io::cancel_token`s and return
`error::canceled`. Cancellation callbacks post; they never resume inline.

## Locality and concurrency
One executor per core, never touched from another thread. Only `interrupt_source::raise`
may be called from interrupt context (or another thread); it is the only atomic.

## Allocation
None. Timer capacity is fixed by `fixed_executor<N>`; frames follow decision 0013/0016.

## Pay-for-use
Stall detection costs one branch per resumption when off. `when_any`, scopes and
interrupts are separate headers.

## Not supported

- More than one core (phase 7, decision 0016): no work stealing, no cross-core wakeups.
- Priorities or deadlines in scheduling: the ready queue is FIFO, with a budget per pass.
- Preemption: a task runs until it awaits.

## Limits and frames
- Fixed limits: `fixed_executor<N>` holds N armed timers (sleeps and deadlines); the
  ready queue is intrusive (its nodes live in the awaiting frames), so it has no
  capacity; `interrupt_source::max_lines` interrupt lines, one per bit of the widest
  always-lock-free word (64 on 64-bit targets, 32 on Cortex-M; decision 0038).
- Frames: `spawn` takes over the task's frame (freed when it ends); `when_any` takes one
  frame plus one per entry; sleeping, yielding and deadlines take none.

## Known hazards
- **A full timer heap fails sleeps.** `sleep_until` and a deadline report
  `no_buffer_space` (a deadline is inactive) when the heap holds N timers. Callers handle
  it (`io::pause_until` yields once instead; a loop that never ends on its own waits with
  `io::backoff_until`, which suspends on `wait_timer_room()` until a timer leaves the
  heap, finding P13B-C1), but a composition whose heap is smaller than its concurrent
  deadlines degrades to unbounded receives and delayed waits. Size N for every timer that
  can be armed at once.
- **`run` returns when its task does, not when every task has ended.** Spawned tasks may
  still be suspended on I/O or timers. Request the stop they observe, then
  `exec::drain(ex, sources...)` before destroying the executor or an I/O backend (whose
  destructor resumes canceled operations). Destroying an executor with a timer still
  armed is an assertion: that timer's task would disarm into freed memory.

## Verification
`tests/executor_test.cpp` (deterministic under `simulation`, threaded interrupt test
under TSan), benchmark smoke test. Mutations of `wait_timer_room` (`tools/mutate.py`,
each `[killed]` by `executor_test`, 2026-12-13): no wake on disarm, no wake on a fired
timer (`timer room`), a woken waiter destroyed before it ran keeping the wake (`passes
its wake on`); `io::backoff_until` returning at the refusal (`backoff_until`).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py executor_bench`.

| Benchmark | ns/op |
|---|---|
| yield round trip through the ready queue | 10.6 |
