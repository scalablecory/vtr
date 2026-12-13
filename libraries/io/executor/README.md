# executor

Status: preview (0.4.0). Single core per executor; multicore runs one per core (decisions 0016, 0029).

Names: target `vtr::executor`, include `<vtr/exec/...>`, namespace `vtr::exec` (decision 0035).

Cooperative coroutine execution for one core. The executor runs ready tasks and timers
and does no I/O itself; an event loop drives it together with I/O sources (an io_uring
ring, a platform's devices, the simulator) and idles in the one blocking source. No
atomics or locks, except the interrupt handoff.

- a FIFO ready queue and an intrusive timer heap (`time::timer_heap`, decision 0093),
  with sleeps and deadlines; arming a timer cannot fail, so a sleep always waits and a
  deadline always bounds what it guards;
- the run loop with bounded budgets and race-free idle;
- structured concurrency: task scopes and races;
- the interrupt-safe completion handoff from handlers to tasks.

Untrusted input: none
Footprint gate: `executor_footprint`

## Files

- `include/vtr/exec/executor.hpp`: `executor`, schedule nodes, timers, sleeps,
  `deadline`, `spawn`, stall detection and statistics.
- `include/vtr/exec/event_loop.hpp`: `run`, `drain`, `event_loop` and `loop_config`.
- `include/vtr/exec/scope.hpp`: `task_scope`.
- `include/vtr/exec/when_any.hpp`: `when_any`, a race over a cancel source.
- `include/vtr/exec/interrupt.hpp`: `interrupt_source`, the one place the single-core
  profile uses atomics.
- `tests/executor_test.cpp`: the executor's tests; `tests/timer_owner_test.cpp`: the
  timer ownership checks, built with `VTR_DEBUG_CHECKS`.

## Targets and profiles
Header-only, portable: hosted, freestanding (compiled in the native probe) and simulated.

## Public API
- `vtr/exec/executor.hpp`: `executor(clock)` (ready queue, timer heap; no storage of
  its own to size), `post`, `run_ready(budget)`, `yield()`, `sleep_for/sleep_until(…,
  token)` (success at the instant, `canceled` on the token: never refused), `deadline`
  (cancels a source at an instant; always armed), `arm`/`disarm` (`void`), `spawn`,
  stall detection, `stats()`.
- `vtr/exec/event_loop.hpp`: `run(ex, [loop_config,] task, blocking_source,
  polled_sources...)`. `loop_config::ready_budget` (default 64) is the number of
  resumptions between I/O polls. `drain(ex, blocking_source, polled_sources...)` runs the
  loop until no spawned task is live (shutdown, after the stop). "Spawned" is
  `executor::spawn`: a `task_scope`'s children are not counted, and are drained only
  through a spawned owner that joins them; a scope is otherwise joined, not drained.
- `vtr/exec/scope.hpp`: `task_scope` (spawn, cancel, join).
- `vtr/exec/when_any.hpp`: structured race over a cancel source.
- `vtr/exec/interrupt.hpp`: `interrupt_source`, the interrupt-safe handoff.
- Example: `examples/ticker.cpp`. Benchmark: `benchmarks/executor_bench.cpp`.

## Ownership and lifetime
Schedule nodes and timers live in the awaiting frames (a sleep's node in the sleeping
frame, a deadline's in the deadline object), so the heap's links are there too and the
executor holds only the heap's root. Destroying a sleeping task disarms
its timer. Destroying a task that was woken but has not yet run takes its node back out of
the ready queue (`executor::unpost`). A schedule node destroyed while queued, or posted
twice, panics. Spawned tasks own themselves; scopes must be joined before they are destroyed.

## Cancellation
Sleeps, interrupt waits and scope members take `io::cancel_token`s and return
`error::canceled`. Cancellation callbacks post; they never resume inline.

## Locality and concurrency
One executor per core, never touched from another thread. Only `interrupt_source::raise`
may be called from interrupt context (or another thread); it is the only atomic.
A timer is armed and disarmed only by its own executor, on that executor's core
(decision 0093): another core cancels through a cancel source or a posted message.
Arming a timer already armed anywhere panics, and so does disarming another executor's
earliest timer; disarming any other timer of another executor panics under
`VTR_DEBUG_CHECKS` (the check climbs the heap). The owner's own `arm` called from the
wrong core is not checked: the executor knows no core identity.

## Allocation
None. Timers need no capacity (their nodes are in their waiters); frames follow decision
0013/0016.

## Pay-for-use
Stall detection costs one branch per resumption when off. `when_any`, scopes and
interrupts are separate headers.

## Not supported

- More than one core (phase 7, decision 0016): no work stealing, no cross-core wakeups.
- Priorities or deadlines in scheduling: the ready queue is FIFO, with a budget per pass.
- Preemption: a task runs until it awaits.

## Limits and frames
- Fixed limits: the timer heap and the ready queue are intrusive (their nodes live in
  the awaiting frames), so neither has a capacity; `interrupt_source::max_lines` interrupt lines, one per bit of the widest
  always-lock-free word (64 on 64-bit targets, 32 on Cortex-M; decision 0038).
- Frames: `spawn` takes over the task's frame (freed when it ends); `when_any` takes one
  frame plus one per entry; sleeping, yielding and deadlines take none.

## Known hazards
- **Timer operations are amortized O(log n), not worst-case.** The pairing heap's
  `pop_expired` and `erase` restructure the children of the removed node; one of them
  can take time linear in the live timers after many inserts with no removal (amortized
  over those inserts). The numbers are in the `time` README.
- **`run` returns when its task does, not when every task has ended.** Spawned tasks may
  still be suspended on I/O or timers. Request the stop they observe, then
  `exec::drain(ex, sources...)` before destroying the executor or an I/O backend (whose
  destructor resumes canceled operations). Destroying an executor with a timer still
  armed is an assertion: that timer's task would disarm into freed memory.

## Verification
`tests/executor_test.cpp` (deterministic under `simulation`, threaded interrupt test
under TSan), benchmark smoke test. Arming never fails: "arming never fails: 5000
sleeps and deadlines at once all fire on time" (more than the 256 the bounded heap
held), and "pause_until waits out every period, and cancellation ends it at once".
Mutations (`tools/mutate.py`, linux-gcc, 2026-12-13), each `[killed]` by
`executor_test`: a deadline that does not arm (`ex.arm(*this, at)` removed); a sleep
that posts itself instead of arming; `io::pause_until` dropping the caller's token
(`pause_until` filter). "drain waits for a scope's children through the spawned task
that owns it": the child is not counted in `live_tasks`, and drain still ends it; the
mutation `drain`'s predicate to `return true;` is `[killed]` (2026-12-13).
`tests/timer_owner_test.cpp` (built with `VTR_DEBUG_CHECKS`, its own binary): disarming
another executor's timer panics, root or not; arming a timer another executor holds
panics; the owner's own disarm of the same shapes passes. Mutation (2026-12-13): the
`VTR_DEBUG_ASSERT(contains(n))` in `timer_heap::erase` removed, `[killed]`. (Weakening
the always-on root check survives this binary, whose debug climb catches the root too;
`time_test` kills that one.)

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py executor_bench`.

| Benchmark | ns/op |
|---|---|
| yield round trip through the ready queue | 10.6 |
