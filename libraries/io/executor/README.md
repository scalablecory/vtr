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
- `include/vtr/exec/when_all.hpp`: `when_all` over a cancel source, a join that cancels
  the others on the first throw.
- `include/vtr/exec/when_any.hpp`: `when_any`, a race over a cancel source.
- `include/vtr/exec/interrupt.hpp`: `interrupt_source`, the one place the single-core
  profile uses atomics.
- `tests/executor_test.cpp`: the executor's tests; `tests/timer_owner_test.cpp`: the
  timer ownership checks, built with `VTR_DEBUG_CHECKS`;
  `tests/executor_exception_test.cpp`: exceptions through scopes, races and spawned
  tasks, and the frames `when_all` and `when_any` elide.

## Targets and profiles
Header-only, portable: hosted, freestanding (compiled in the native probe) and simulated.

## Public API
API: `vtr/exec/executor.hpp` (`executor`, its sleeps, `deadline` and `spawn`) and
`vtr/exec/event_loop.hpp` (`run`, `drain`); the headers in `## Files` state each
contract. A sleep never fails: it succeeds at its instant or ends `canceled` on its
token. `drain` counts only `executor::spawn`'s tasks: a `task_scope`'s children end
through a spawned owner that joins them. Example: `examples/ticker.cpp`. Benchmark:
`benchmarks/executor_bench.cpp`.

## Ownership and lifetime
Schedule nodes and timers live in the awaiting frames (a sleep's node in the sleeping
frame, a deadline's in the deadline object), so the heap's links are there too and the
executor holds only the heap's root. Destroying a sleeping task disarms
its timer. Destroying a task that was woken but has not yet run takes its node back out of
the ready queue (`executor::unpost`). A schedule node destroyed while queued, or posted
twice, panics. Spawned tasks own themselves; scopes must be joined before they are destroyed.

### Errors
The executor throws nothing of its own (decision 0096 items 6 and 16):

- `run`, `event_loop`, `drain`, `spawn`, the timer callbacks and the cancellation
  callbacks are `noexcept`: a source's `poll` or `wait` that throws ends in
  `std::terminate`, the platform's panic.
- An exception that leaves a task given to `spawn` or `run` panics: "exception escaped
  the detached task NAME (TYPE)", NAME being `spawn`'s optional name or `exec::run`. A
  service loop catches its failures itself, counts them and suspends before retrying.
- `spawn` and `task_scope::spawn` start the task now, to its first suspension, and
  return `bool`: false when the starter's frame was refused (out of memory, decision
  0124; the task destroyed unstarted, uncounted). The task's own frame was made by the
  call that built the task, which throws `out_of_space` on refusal before `spawn` runs.
- `task_scope`: the first child exception is kept and the scope requests cancellation
  through its token; `join` waits until every child has ended (cancellation is not
  reclamation), then rethrows it. Later ones are counted in `failures_dropped()` and
  released at once, so a scope holds at most one exception slot. The token stays
  requested. Guarantee: basic (the scope is joined and reusable).
- `when_any`: an entry that throws ends the race as a return would (it requests
  cancellation); once every entry has finished, the first exception is rethrown and no
  index is returned.
- `exec::when_all(src, tasks...)`: the first task to throw requests cancellation on
  `src`, as `task_scope` does through its token; the join waits for every task, then
  rethrows that exception (later ones are released unseen, `vtr::when_all`'s rule). A
  task that returns requests nothing. `vtr::when_all`, which sees no source, lets the
  others run on.
- Sleeps, interrupt waits and cancellation return values; nothing here is thrown across
  cores: an executor resumes its tasks only on its own core.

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
Stall detection costs one branch per resumption when off. `when_any`, `when_all`, scopes
and interrupts are separate headers.

## Not supported

- More than one core (phase 7, decision 0016): no work stealing, no cross-core wakeups.
- Priorities or deadlines in scheduling: the ready queue is FIFO, with a budget per pass.
- Preemption: a task runs until it awaits.

## Limits and frames
- Fixed limits: the timer heap and the ready queue are intrusive (their nodes live in
  the awaiting frames), so neither has a capacity; `interrupt_source::max_lines` interrupt lines, one per bit of the widest
  always-lock-free word (64 on 64-bit targets, 32 on Cortex-M; decision 0038).
- Frames: `spawn` takes over the task's frame (freed when it ends). `when_any` and
  `exec::when_all` take one frame of their own plus two per entry (the entry's wrapper
  and `vtr::when_all`'s), besides the entries' own frames. Awaited at once under an
  optimizing Clang, the entry's wrapper and the entry's own frame are elided, and so is
  `exec::when_all`'s frame: one per entry remains (`coro`'s README, "Limits and
  frames"). Sleeping, yielding and deadlines take none.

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
- **A throw between a `task_scope`'s first spawn and its join panics.** The scope is
  destroyed with children live, which it asserts. The call that makes a second child is
  enough: `scope.spawn(g())` throws `out_of_space` when `g`'s frame is refused. Make the
  tasks before the first spawn, or catch, cancel and join.

## Verification
`tests/executor_test.cpp` (deterministic under `simulation`, threaded interrupt test
under TSan), benchmark smoke test. Arming never fails: "arming never fails: 5000
sleeps and deadlines at once all fire on time" (more than the 256 the bounded heap
held), and "pause_until waits out every period, and cancellation ends it at once".
"drain waits for a scope's children through the spawned task that owns it"; "spawn and
task_scope::spawn run the task to its first suspension before they return", the
eager start `http::serve`'s connection tasks rely on.
`tests/executor_exception_test.cpp`: a scope whose child throws cancels the sibling on
its token, joins the one without it, rethrows the first and counts the second; a join
after a rethrow returns; `when_any` ends on a throw; `exec::when_all` cancels the
others on the first throw and requests nothing when all return; under an optimizing
Clang, its and `when_any`'s entries take no frames of their own; cancellation stays a
value through three frames; the panics of a spawned and a run task, with their names;
`static_assert`s that the loop's entries are `noexcept`. `coro_exceptions_qemu` (the
`coro` README) runs the scope and `exec::when_all` on the in-tree runtime.
`tests/timer_owner_test.cpp` (built with `VTR_DEBUG_CHECKS`, its own binary): disarming
another executor's timer panics, root or not; arming a timer another executor holds
panics; the owner's own disarm of the same shapes passes.
The mutation specs, each killed, are in `tests/mutations.json`; the one of
`timer_heap::erase`'s debug check that `timer_owner_test` kills is in `time`'s
`tests/mutations.json` (weakening the always-on root check survives this binary, whose
debug climb catches the root too; `time_test` kills that one).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py executor_bench`.

| Benchmark | ns/op |
|---|---|
| yield round trip through the ready queue | 10.6 |

2026-12-14, same machine and preset, median of five runs at a load of 1.6 to 2.0
(provisional: the lock taken at `--max-load 2.0`): before (E6) and after the loop became
`noexcept` and exceptions cross `co_await`, the yield round trip is 11.7 and 11.1 ns,
unchanged within the noise.

Instructions (`tools/perf/insn.py`, linux-clang, 2026-12-23): a pass of the loop that
finds nothing to do is 46.1 with no timer armed and 50.1 with one, about 27 of them the
clock's reading through `std::chrono`. Skipping the reading when no timer is armed makes
the first 12.1 and the second 52.1. It is not done: 3 of the 387,351 passes of
hello-web's twin had no timer armed, so it would add to nearly every pass.
