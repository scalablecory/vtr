# executor tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/io/executor/tests/mutations.json`),
each killed. The one of `timer_heap::erase`'s debug check that `timer_owner_test` kills is
in `time`'s `tests/mutations.json`: weakening the always-on root check survives this
binary, whose debug climb catches the root too, and `time_test` kills that one.

- `executor_test.cpp`, deterministic under `simulation`, with a threaded interrupt test
  that runs under TSan. Among its cases:
  - "arming never fails: 5000 sleeps and deadlines at once all fire on time";
  - "pause_until waits out every period, and cancellation ends it at once";
  - "within ends a sleep at its limit, and leaves no timer armed" (async-io's `within`);
  - "drain waits for a scope's children through the spawned task that owns it";
  - "spawn and task_scope::spawn run the task to its first suspension before they return",
    the eager start that `http::serve`'s connection tasks rely on;
  - "a task that yields has the loop look at timers and sources before its next turn" and
    "tasks that yield share a pass, up to its budget", on a clock that only computing
    moves.
- `executor_idle_test.cpp` (9 cases), over played sources that keep what they are given
  until their `poll()`: no sleep with work left that a task, a timer, or a task woken by
  an earlier or later source gave; none when the last poll made the loop done; an
  interrupt after the last poll; a timer armed after the timers were looked at; one pass
  for each of a hundred sleeps. Random tasks from 300 seeds do the same at the same times
  as with a loop that looks twice.
- `executor_run_test.cpp`: `run.hpp`'s `run`, with a device that answers after a time,
  once simulated and once real. Results of each form, one that can only be moved included;
  the time of simulated sources with an executor and without; the three ways in which
  nothing can come any more, which panic; an exception that leaves the task. In each form,
  the end of a task whose frame Clang puts on the stack of the function that calls `run`.
- `executor_launch_test.cpp`: `run(launch)` gives the task's result, waits for what was
  spawned, and throws what the task threw once nothing else runs; with a spawned task
  still running it panics, early or late, with the exception's text and the count; a long
  text is cut and the advice is not; a wait for what cannot come panics; a launch that
  takes the machine gets it, on a machine with and without a clock; an executor over a
  plain clock.
- `executor_quiet_timer_test.cpp` (6 cases): `armed_timers` leaves a quiet timer out
  however it is armed, moved, disarmed or destroyed; it fires while the loop runs and may
  be armed again from there; one that is due after a run fires in the next, or never when
  its owner goes between the two; the executor that goes first panics; `run(launch)` ends
  beside one, in simulated time and on this machine; ten thousand sleepers beside one.
  `network_test` has it with `net::run`, and `coro_exceptions_qemu` in an image.
- `executor_core_use_test.cpp` (4 cases): `core_use.hpp`'s count after an hour asleep and
  an hour of computing, around waits, when the core changes after the clock was read, and
  read by another thread while it changes, where a torn half would show.
- `executor_race_test.cpp`: the two races and `exec::when_all` over calls. Each way that a
  task can end against each call (a value, a no, an exception, a stop from outside);
  results of one type, of several and none; a race in a limit; each form with its frames
  in memory that it was given, and with one of them refused; a call that throws before it
  gives a task; the waiting coroutine destroyed.
- `executor_callback_test.cpp` (8 cases): the answer before the stop, and the stop before
  the answer, with the undo and a late call; a stop that was there already, and one from
  within `begin`, before and after an answer; no value, and a failure; an answer that
  cannot be made; the coroutine destroyed while it waits and between the answer and its
  turn; a limit, a race and a scope around it. (`coro`'s `coro_callback_test.cpp` has the
  rest.)
- `executor_with_scope_test.cpp`: a scope's result, tasks that start tasks, one that ends
  at once, failures of the call, of its task and of a started one, a stop from inside and
  outside, refused frames, the waiting coroutine destroyed while tasks run and while one
  ends, and the walk from a task to the coroutine that waits for the scope.
- `executor_refused_test.cpp`: `event_loop.hpp`'s `run` without memory for its starter
  throws, starts nothing and works again after. Programs over `run`, `spawn`,
  `task_scope`, `when_all` and `when_any` run once for each frame they take, with that
  frame refused, and once more with every later one refused too: each program is told and
  ends, and each task that began has ended.
- `executor_exception_test.cpp`: a scope whose child throws cancels the sibling on its
  token, joins the one without it, rethrows the first and counts the second; a join after
  a rethrow returns; `when_any` ends on a throw; `exec::when_all` cancels the others on
  the first throw and requests nothing when all return; under an optimizing Clang, its and
  `when_any`'s entries take no frames of their own; cancellation stays a value through
  three frames; the panics of a spawned and a run task, with their names; `static_assert`s
  that `event_loop` and `drain` are `noexcept`. `coro_exceptions_qemu` (the `coro` README)
  runs the scope and `exec::when_all` on the in-tree runtime.
- `executor_interrupt_gate_test.cpp`: a wait that sleeps opens its own line once, with its
  waiter in place; one that ends at once or is canceled opens nothing; a line raised and
  not yet polled is opened and wakes its task once; a driver that sleeps before it waits
  keeps its line shut meanwhile.
- `executor_interrupt_spin_test.cpp`, built with `VTR_DEBUG_CHECKS` in a binary of its
  own: a line whose device is never served panics by its number; a poll that finds the
  line quiet starts the count again; a source without a gate counts nothing; an `on_line`
  whose line is raised again and again with nothing for its device to do panics too.
- `executor_on_line_test.cpp`: `on_line` opens its line at first and after each poll that
  followed an interrupt, not before the poll; a device with work left interrupts again;
  without an interrupt the line stays as it is; a device that has to be told of each
  interrupt is told, once and before its poll; the device's deadline is passed on.
- `timer_owner_test.cpp`, built with `VTR_DEBUG_CHECKS` in a binary of its own: disarming
  another executor's timer panics, root or not; arming a timer another executor holds
  panics; the owner's own disarm of the same shapes passes.
