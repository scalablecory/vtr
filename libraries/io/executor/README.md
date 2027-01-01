# executor

Status: preview (0.4.0). Single core per executor; multicore runs one per core (decisions
0016, 0029).

Names: target `vtr::executor`, include `<vtr/exec/...>`, namespace `vtr::exec` (decision
0035).

**[How to use it](USAGE.md)**: a first program, time limits, services that run until they
are stopped, what a task costs, and what to do when one fails.

Cooperative coroutine execution for one core. The executor runs ready tasks and timers
and does no I/O itself; an event loop drives it together with I/O sources (an io_uring
ring, a platform's devices, the simulator) and idles in the one blocking source. No
atomics or locks, except the interrupt handoff.

- a FIFO ready queue and an intrusive timer heap (`time::timer_heap`, decision 0093),
  with sleeps and deadlines; arming a timer cannot fail, so a sleep always waits and a
  deadline always bounds what it guards;
- the run loop with bounded budgets and race-free idle;
- a whole program in one call, `exec::run(launch)`, on Linux, Windows, a board or the
  simulator (decision 0252);
- structured concurrency: scopes, joins and races of tasks that return results, each with
  the token that stops them;
- a wait for whatever calls back, which a token stops too;
- the interrupt-safe completion handoff from handlers to tasks.

Header-only and portable: hosted, freestanding (compiled in the native probe) and
simulated.

Untrusted input: none
Footprint gate: `executor_footprint`

## Files

- `include/vtr/exec/executor.hpp`: `executor`, schedule nodes, timers, sleeps,
  `deadline`, `spawn`, stall detection and statistics.
- `include/vtr/exec/quiet_timer.hpp`: `quiet_timer`, for a library that gives something
  back after a pause, which no program should wait for.
- `include/vtr/exec/event_loop.hpp`: `run`, `drain`, `event_loop`, `turn` (one pass of it,
  for a loop of your own), `loop_config` and the concept `simulated_source`.
- `include/vtr/exec/run.hpp`: `run` for a task with a result, for sources that cannot
  sleep, for simulated ones, and without an executor (decision 0243).
- `include/vtr/exec/launch.hpp`: `run(machine, launch)`, a program on a machine that has a
  clock: it makes the executor and drives it until all has ended.
- `include/vtr/exec/this_machine.hpp`: `run(launch)` for Linux and Windows, and
  `run(machine, launch)` for a machine with no clock, as a ring and a port are.
- `include/vtr/exec/program.hpp`: `program`, which sleeps until a timer is due or another
  thread rings its doorbell, and `run(launch)` for a program on it (decision 0283).
- `include/vtr/exec/with_scope.hpp`: `with_scope` and `open_scope`, as many tasks as one
  likes, which have ended when the await goes on.
- `include/vtr/exec/when_all.hpp`: `when_all` of calls that take a token, with their
  results, a join that stops the others on the first throw; and the older form over a
  cancel source.
- `include/vtr/exec/when_any.hpp`: the races `when_any` and `first_answer`, with the
  winner's result; and the older `when_any` over a cancel source.
- `include/vtr/exec/callback.hpp`: `callback`, a wait for something that calls back, which
  a token stops.
- `include/vtr/exec/scope.hpp`: `task_scope`, the older scope, for one that is a member.
- `include/vtr/exec/detail/calls.hpp`: what the joins and races ask of a call, and how
  they start several.
- `include/vtr/exec/interrupt.hpp`: `interrupt_source`, the one place the single-core
  profile uses atomics; `basic_interrupt_source`, whose `wait` opens the line on a machine
  that shuts lines (decision 0237); `interrupt_sink`, the part of both that a handler
  needs.
- `include/vtr/exec/core_use.hpp`: `core_use` and `core_watch`, how long a core without an
  operating system was busy, counted where it goes to sleep, and what counts as that;
  `shared_core_watch` for one that other cores ask too.
- `include/vtr/exec/on_line.hpp`: `on_line`, a device with the line that it holds until it
  is served, as one source for the loop (decision 0246).

## Ownership, cancellation, allocation

- **Nodes live in the awaiting frames.** A sleep's schedule node and timer are in the
  sleeping frame, a deadline's in the deadline object, and the executor holds only the
  heap's root. Destroying a sleeping task disarms its timer. Destroying a task that was
  woken but has not yet run takes its node back out of the ready queue
  (`executor::unpost`). A schedule node destroyed while queued, or posted twice, panics.
- **A scope, a join and a race own their tasks.** `with_scope`, `exec::when_all(calls)`,
  `when_any(calls)` and `first_answer` go on when each of their tasks has ended, whatever
  ended them. A coroutine that is destroyed while it waits in one destroys the tasks that
  still run, as long as none is in the middle of a stream's operation, which is a usage
  error as ever.
- **Spawned tasks own themselves;** a `task_scope` must be joined before it is destroyed.
  `drain` counts only `executor::spawn`'s tasks: a `task_scope`'s children end through a
  spawned owner that joins them.
- **Cancellation:** sleeps, interrupt waits and scope members take `io::cancel_token`s
  and return `error::canceled`. A sleep never fails: it succeeds at its instant or ends
  `canceled` on its token. Cancellation callbacks post; they never resume inline.
- **One core:** an executor is never touched from another thread. Only
  `interrupt_source::raise` may be called from interrupt context (or another thread); it
  is the only atomic. A timer is armed and disarmed only by its own executor, on that
  executor's core (decision 0093): another core cancels through a cancel source or a
  posted message. Arming a timer already armed anywhere panics, and so does disarming
  another executor's earliest timer; disarming any other timer of another executor panics
  under `VTR_DEBUG_CHECKS` (the check climbs the heap). The owner's own `arm` called from
  the wrong core is not checked: the executor knows no core identity.
- **Allocation:** none by the executor. Coroutine frames, `spawn`'s included, follow
  decisions 0013 and 0016. `run` for a `task<void>` in `event_loop.hpp` takes a starter's
  frame; those in `run.hpp` take none.
- **What is not used costs nothing** but one branch per resumption for stall detection
  when it is off. `when_any`, `when_all`, scopes and interrupts are separate headers.

### Errors
What a task throws goes to whoever awaits it (decision 0096 items 6 and 16). In
`when_any`, `exec::when_all` and `with_scope` the first failure asks the other tasks to
stop, and is thrown from the await when all have ended; later ones are released unseen. In
`first_answer` a failure ends only its own task, and the first one is thrown when nobody
has an answer. A frame that is refused is such a failure: `out_of_space`. Beside that:

- `run(launch)` and `run(machine, launch)` throw what `launch` or its task throws, when
  nothing else runs any more. When a spawned task still runs then, the program ends with a
  panic that has the exception's text and the number of tasks left, since nobody can stop
  them.
- `event_loop.hpp`'s `run(ex, task, machine)` throws `out_of_space` (`no_space`) when its
  starter's frame is refused. The task is then destroyed unstarted, no source was polled,
  and the executor is as it was: call `run` again when there is memory.
- `event_loop`, `drain`, `spawn`, the timer callbacks and the cancellation callbacks are
  `noexcept`, and `run`'s loop is one: a source's `poll` or `wait` that throws ends in
  `std::terminate`, the platform's panic.
- An exception that leaves a task given to `spawn`, or to a `run` that takes an executor
  and a task (that of `run.hpp` is `noexcept`), panics: "exception escaped the detached
  task NAME (TYPE)", NAME being `spawn`'s optional name or `exec::run`. A service loop
  catches its failures itself, counts them and suspends before retrying. That includes
  `out_of_space` from a call that makes a task, a `when_all` or a `when_any` in the main
  task.
- `spawn` and `task_scope::spawn` start the task now, to its first suspension, and
  return `bool`: false when the starter's frame was refused (out of memory, decision
  0124; the task destroyed unstarted, uncounted). The task's own frame was made by the
  call that built the task, which throws `out_of_space` on refusal before `spawn` runs.
- `task_scope`: the first child exception is kept and the scope requests cancellation
  through its token; `join` waits until every child has ended (cancellation is not
  reclamation), then rethrows it. Later ones are counted in `failures_dropped()` and
  released at once, so a scope holds at most one exception. The token stays
  requested. Guarantee: basic (the scope is joined and reusable).
- `when_any(src, tasks...)`: an entry that throws ends the race as a return would (it
  requests cancellation); once every entry has finished, the first exception is rethrown
  and no index is returned.
- `exec::when_all(src, tasks...)`: the first task to throw requests cancellation on
  `src`, as `task_scope` does through its token; the join waits for every task, then
  rethrows that exception (later ones are released unseen, `vtr::when_all`'s rule). A
  task that returns requests nothing. `vtr::when_all`, which sees no source, lets the
  others run on.
- `co_await exec::callback(...)` throws what `done.fail` was given, what making the answer
  threw, what `begin` throws, and `out_of_space` when `coro`'s table of callbacks cannot
  grow. A stop is the value `canceled`.
- Sleeps, interrupt waits and cancellation return values; nothing here is thrown across
  cores: an executor resumes its tasks only on its own core.

## Limits and frames

- Fixed limits: the timer heap and the ready queue are intrusive (their nodes live in
  the awaiting frames), so neither has a capacity; `interrupt_source::max_lines`
  interrupt lines, one per bit of the widest always-lock-free word (64 on 64-bit targets,
  32 on Cortex-M; decision 0038).
- Frames of `with_scope`, `exec::when_all(calls)`, `when_any(calls)` and `first_answer`:
  one around each task beside the task's own (`executor_cost` counts them): 80, 80 and 72
  bytes with GCC, 64, 64 and 56 with Clang, the last for both races. They come from the
  default pool or, with `std::allocator_arg` and an allocator in front, from there. They
  have none of their own: what they keep lies in the awaiting coroutine. A scope takes the
  one around the task that its call returned, too.
- Frames of the older forms: `spawn` takes over the task's frame (freed when it ends) and
  adds a starter's. `when_any` and `exec::when_all` over a source take one frame of their
  own plus two per entry (the entry's wrapper and `vtr::when_all`'s), besides the entries'
  own frames. Awaited at once under an optimizing Clang, the entry's wrapper and the
  entry's own frame are elided, and so is `exec::when_all`'s frame: one per entry remains
  (`coro`'s README, "Limits and frames"). Sleeping, yielding, deadlines and callbacks take
  none.

## Known hazards

- **Timer operations are amortized O(log n), not worst-case.** The pairing heap's
  `pop_expired` and `erase` restructure the children of the removed node; one of them
  can take time linear in the live timers after many inserts with no removal (amortized
  over those inserts). The numbers are in the `time` README.
- **A `run` that takes an executor and a task returns when the task does, not when every
  task has ended.** (`run(launch)` waits for all.) Spawned tasks may still be suspended on
  I/O or timers. Request the stop they observe, then `exec::drain(ex, sources...)` before
  destroying the executor or an I/O backend (whose destructor resumes canceled
  operations). Destroying an executor with a timer still armed is an assertion: that
  timer's task would disarm into freed memory.
- **A throw between a `task_scope`'s first spawn and its join panics.** The scope is
  destroyed with children live, which it asserts. The call that makes a second child is
  enough: `scope.spawn(g())` throws `out_of_space` when `g`'s frame is refused. Make the
  tasks before the first spawn, or catch, cancel and join. `with_scope` has no such
  hazard.
- **A limit, a race and a scope wait for a task that ignores its token.** Stopping is a
  request: `io::within`, `when_any`, `first_answer`, `exec::when_all` and `with_scope` go
  on only when their tasks have ended, so one that does not listen holds them for as long
  as it runs.
- **`run(launch)` does not return while a spawned service runs.** It waits for all that
  `ex.spawn` started, and asks nobody to stop. Start a service in `with_scope` or beside
  the work in `when_any`.
- **Many ready tasks hold up timers and I/O.** Each task that was ready before a yield
  has its turn before the loop looks at the clock and the sources, up to
  `loop_config::ready_budget` tasks (64) a pass, and a woken task goes behind those that
  are ready. With steps of 5 ms, a 1 ms sleep wakes 9 ms after its start beside one task
  that yields, 99 ms beside 10 and 5.3 s beside 1,000. A smaller budget does not help
  the woken task: it still waits for its turn.
- **A main task that nothing can wake never returns.** `run` cannot tell it from one that
  waits for a peer, unless the blocking source can: `sim::world` panics and says what
  waits (`stalled`, in `event_loop.hpp`). `run.hpp`'s `run` panics too when every source
  is simulated, none has anything due and no timer is armed.
- **A driver that waits for its line without serving the device never lets the core
  sleep.** The wait opens the line and the device interrupts at once. The other tasks
  still run. With `VTR_DEBUG_CHECKS` a source with a gate panics after 100,000 such waits.
- **An interrupt may come with nothing to serve.** Drivers ask the device, and never count
  interrupts as events.
- **Stall detection does not see a task's first step:** `run` and `spawn` start a task
  outside a timed pass. A task that begins with `co_await ex.yield()` is timed whole.

## Not supported

- More than one core (phase 7, decision 0016): no work stealing, no cross-core wakeups.
- Priorities or deadlines in scheduling: the ready queue is FIFO, with a budget per pass.
- Preemption: a task runs until it awaits.
- Waiting for a signal, such as Ctrl-C: it has to come through the machine, and no machine
  of vtr brings it yet.

## Verification

Deterministic tests under `simulation` of the queue, the timers, spawning, draining,
scopes and races, the loop that sleeps only when nothing it could see is left, `run` with
results and with simulated and real sources, when a wait
opens its interrupt line, a threaded interrupt test under TSan, and the ways an exception
leaves a task, with the panics' names. A sweep refuses each coroutine frame of `run`,
`spawn`, scopes and races in turn, and each program ends. A core's busy time is asked
while it sleeps, while it computes and, under TSan too, from another thread. The timer
ownership checks have a binary of their own, built with `VTR_DEBUG_CHECKS`. The examples'
outputs are tests too. What each file covers and where its mutations are is in
`tests/README.md`.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py executor_bench`.

| Benchmark | ns/op |
|---|---|
| yield round trip through the ready queue | 10.6 |

That is a yield without a pass of the loop, which a lone task's yield takes since: the
instructions below have both.

2026-12-14, same machine and preset, median of five runs at a load of 1.6 to 2.0
(provisional: the lock taken at `--max-load 2.0`): before (E6) and after the loop became
`noexcept` and exceptions cross `co_await`, the yield round trip is 11.7 and 11.1 ns,
unchanged within the noise.

Instructions (`tools/perf/insn.py`, 2026-12-24), before and after a yield began to end
the pass:

| Benchmark | linux-clang | linux-gcc |
|---|---|---|
| a lone task's yield, now with a pass of the loop | 64.2, 146.1 | 142.8, 274.1 |
| a pass that finds nothing to do, no timer armed | 46.1, 45.1 | 108.1, 97.1 |
| a pass that finds nothing to do, a timer armed | 50.1, 49.1 | 123.1, 112.1 |
| a pass that resumes one task | 100.1, 101.1 | 232.1, 228.1 |
| a spawn | 269.7, 269.7 | 795.5, 795.5 |

About 27 of a pass's instructions under Clang are the clock's reading through
`std::chrono`. Skipping it when no timer is armed made an idle pass 12.1 without one and
52.1 with one (2026-12-23). It is not done: 3 of the 387,351 passes of hello-web's twin
had no timer armed, so it would add to nearly every pass. Timing a task's first step for
stall detection would add 17 instructions to each spawn under Clang and 15 under GCC, in
programs without a threshold too, so it is not done either.

The calls that hand out a token beside the older forms, with tasks that end at once
(instructions, the same tool, 2026-12-25). Only the calls give the tasks' results:

| Benchmark | linux-clang | linux-gcc |
|---|---|---|
| `when_all` of two: over a source, of calls | 520.7, 629.7 | 3036.1, 1966.9 |
| `when_any` of two: over a source, of calls | 578.7, 496.7 | 2888.1, 2099.0 |
| three tasks: `task_scope`, `with_scope` | 874.7, 877.7 | 2424.8, 2253.9 |
| one task: alone, `within` a limit | 50.6, 212.7 | 440.7, 720.8 |

Where the difference goes with Clang (`insn.py --by-function`): a task that a call makes
has a frame of its own, which Clang puts into the caller when the task is awaited where it
is made. That is some 55 instructions a task, allocation included, and all of the 109 that
`when_all` of calls costs more. Its places for results cost nothing where no task returns
anything: there are none. Of the 162 for a limit, 57 are that frame, 18 read the clock and
24 take the timer out again; the other 63 put it in, link the token and hand the result
on.
