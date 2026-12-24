# executor: many things at once, on one thread

A program that waits for ten things at the same time gets hard to read. With a thread for
each, what they share needs a lock, and a thread that is stuck in a call is hard to stop.
With one loop and callbacks, a plan of three steps is spread over three functions. Here
each of the ten is a coroutine that reads from top to bottom, all of them run on one
thread, and any of them can have a time limit or be asked to stop.

It is for programs that mostly wait. One thread computes on one core, so look elsewhere
for a way to spread a calculation over eight.

## A first program

A countdown, and a tank that fills in the meantime:

<!-- example: examples/executor_launch.cpp -->
```cpp
// A very small rocket. The countdown runs while the tank fills, both on one thread.
#include "this_machine.hpp"

#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>

using namespace vtr;

task<void> count_down(exec::executor& ex) {
  for (const int left : {3, 2, 1}) {
    std::printf("%d\n", left);
    co_await ex.sleep_for(time::milliseconds(200));
  }
}

task<void> fill_tank(exec::executor& ex) {
  co_await ex.sleep_for(time::milliseconds(100)); // the valve opens
  for (const int percent : {30, 60, 100}) {
    std::printf("    the tank is at %d %%\n", percent);
    co_await ex.sleep_for(time::milliseconds(200));
  }
}

task<void> launch(exec::executor& ex) {
  co_await when_all(count_down(ex), fill_tank(ex));
  std::puts("lift-off");
}

int main() {
  this_machine machine;
  exec::executor ex{time::clock_ref(machine)};
  exec::run(ex, launch(ex), machine);
}
```

<!-- output: examples/executor_launch.out -->
```text
3
    the tank is at 30 %
2
    the tank is at 60 %
1
    the tank is at 100 %
lift-off
```

`co_await` is where a task steps aside: `sleep_for` lets the others go on for that long.
Between two `co_await`s nobody else runs, so the two can share a variable without a lock.
`when_all` starts both and goes on when both are done. Tasks that are due at the same
moment go on in no particular order.

`machine` is the part that belongs to your program. An executor does not know what it runs
on, so it asks for the time and for a way to sleep. For a program that only waits for
time, this is all of it, for you to copy:

<!-- example: examples/this_machine.hpp -->
```cpp
// What an executor needs from the machine it runs on: the time, and a way to sleep.
#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vtr/time/time.hpp>

struct this_machine {
  vtr::time::instant now() const noexcept {
    const auto since = std::chrono::steady_clock::now().time_since_epoch();
    return {std::chrono::duration_cast<std::chrono::nanoseconds>(since).count()};
  }

  // Has anything happened? Sockets and files would be looked at here; this one has none.
  bool poll() noexcept { return false; }

  // Every task waits: sleep until the first of them wants to go on.
  void wait(vtr::time::instant until) noexcept {
    if (until == vtr::time::instant::max()) { // no task waits for a time
      std::fputs("every task waits for something that cannot happen\n", stderr);
      std::exit(1);
    }
    std::this_thread::sleep_for(std::chrono::nanoseconds((until - now()).ns));
  }
};
```

Once you have sockets or files, you do not write this. On Linux, a ring of
[`uring`](../../../hal/linux/uring/README.md) takes the place of `machine`, and on Windows
a port of [`iocp`](../../../hal/windows/iocp/USAGE.md). Each comes with a
`monotonic_clock` for the time. `run`, the sleeps and your tasks stay as they are.

Link `vtr::executor`. Beyond the headers above, what follows needs:

| Header | for |
|---|---|
| `<vtr/exec/when_any.hpp>` | the first of several |
| `<vtr/exec/when_all.hpp>` | all of several, and a failure stops the others |
| `<vtr/exec/scope.hpp>` | `task_scope` |
| `<vtr/core/failure.hpp>` | `failure` and `raise` |
| `<vtr/sim/world.hpp>` | the simulated clock, from `vtr::simulation` |

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Stop waiting after five seconds

A valve that needs one turn a second. A `cancel_source` is a switch that is thrown once,
its token is how others see it, and a `deadline` throws it when the time has come:

<!-- example: examples/valve.hpp#valve -->
```cpp
// True when the valve is open. Gives up when `stop` says so.
inline vtr::task<bool> open_valve(vtr::exec::executor& ex, int turns, vtr::io::cancel_token stop) {
  for (int turn = 0; turn < turns; ++turn)
    if (!co_await ex.sleep_for(vtr::time::seconds(1), stop)) // the wait was cut short
      co_return false;
  co_return true;
}

// The same, but for five seconds at most.
inline vtr::task<bool> open_in_time(vtr::exec::executor& ex, int turns,
                                    vtr::io::cancel_token stop = {}) {
  vtr::io::linked_cancel_source give_up(stop); // when `stop` does, or when time is up
  const vtr::exec::executor::deadline limit(ex, give_up.source(), ex.now() + vtr::time::seconds(5));
  co_return co_await open_valve(ex, turns, give_up.token());
}
```

A time limit asks, it does not force: it reaches the waits that were given the token, and
no others. Such a sleep ends at once and says so: an `if` around it is true when it slept
to its end. So pass the token on to all that you call, and look at the answer. When a turn
and the limit come at the same moment, the limit wins. A task that computes for long
between its waits notices a limit late; what to do is
[further down](#when-it-goes-wrong).

The `linked_cancel_source` is a switch that somebody else can throw as well, so that
whoever calls `open_in_time` can end it before its time. Its caller can tell the two
apart: `stop.requested()` is true when it was not the limit. Without a token, `= {}`,
there is nobody else.

When there are two answers and the first one counts, `when_any` waits for the first task
to end and throws the switch for the rest:

<!-- example: examples/executor_limit.cpp#race -->
```cpp
// Stands in for a radio: `heard` when somebody has spoken, and not when `stop` ended it.
task<void> listen(exec::executor& ex, int after, bool& heard, io::cancel_token stop) {
  if (co_await ex.sleep_for(time::seconds(after), stop))
    heard = true;
}

task<bool> may_launch(exec::executor& ex, int ground_after, int crew_after) {
  bool go = false, hold = false;
  io::cancel_source over;
  co_await exec::when_any(over, listen(ex, ground_after, go, over.token()),
                          listen(ex, crew_after, hold, over.token()));
  co_return go && !hold;
}
```

`when_any` returns the number of the task that ended first, 0 for the first in the list.
That one has ended, but it need not have an answer: somebody may have stopped it. So let
each task write down what it has, as `listen` does.

`when_any` too waits until each task has ended. A loser that ignores its token holds you
up for as long as it takes, and when any of them throws, you get the exception and no
winner. A task that is told to stop should return. A morning with a good valve and a bad
one, and with a silent crew and a quick one:

<!-- example: examples/executor_limit.cpp#morning -->
```cpp
for (const int turns : {3, 60}) {
  const bool open = co_await open_in_time(ex, turns);
  std::printf("%2d s: %s\n", seconds(ex), open ? "the valve is open" : "the valve is stuck");
}
for (const int crew_after : {90, 2}) {
  const bool go = co_await may_launch(ex, 4, crew_after);
  std::printf("%2d s: %s\n", seconds(ex), go ? "ground says go" : "the crew says hold");
}
```

<!-- output: examples/executor_limit.out -->
```text
 3 s: the valve is open
 8 s: the valve is stuck
12 s: ground says go
14 s: the crew says hold
```

This program and the next ones run on a simulated clock, which jumps to whatever comes
next. That is why their times are exact, and why they are done at once.

## Leave something running, and stop it in the end

A beacon tells the ground where you are, every ten seconds, for as long as you fly.
Nobody waits for it, so it is started with `spawn`:

<!-- example: examples/executor_beacon.cpp#flight -->
```cpp
task<void> flight(exec::executor& ex, io::cancel_source& landed) {
  if (!ex.spawn(beacon(ex, landed.token()), "beacon")) // starts it and goes on
    std::puts("no memory for the beacon");
  co_await ex.sleep_for(time::seconds(45));
  std::printf("%2d s: landed\n", seconds(ex));
  landed.request_cancel();
}
```

`spawn` runs the beacon as far as its first wait and returns. When there is no memory for
the beacon, it says `false`, or the call `beacon(...)` throws `vtr::out_of_space` before
that. The second argument is a name for the message if the beacon fails.
`main` waits for both:

<!-- example: examples/executor_beacon.cpp#main -->
```cpp
io::cancel_source landed;
exec::executor ex{time::clock_ref(clock)};
exec::run(ex, flight(ex, landed), world); // returns when flight does
exec::drain(ex, world);                   // returns when the beacon is off, too
```

`run` returns when the task that you gave it is done, whoever else is still running.
`drain` goes on until all that `ex.spawn` started has ended too. It asks nobody to stop,
so throw the switch first. Whatever a spawned task uses has to outlive it, here `landed`,
which is made before the executor.

A task that nobody waits for has nobody to throw to, either. The beacon catches every
`failure`, which is all that vtr throws, and waits before it tries again:

<!-- example: examples/executor_beacon.cpp#beacon -->
```cpp
task<void> beacon(exec::executor& ex, io::cancel_token stop) {
  while (!stop.requested()) {
    time::duration pause = time::seconds(9);
    try {
      co_await send_position(ex, stop);
      std::printf("%2d s: position sent\n", seconds(ex));
    } catch (const failure& e) { // the radio, or no memory
      std::printf("%2d s: no position: %s\n", seconds(ex), e.what());
      pause = time::seconds(4); // sooner than usual
    }
    (void)co_await ex.sleep_for(pause, stop);
  }
  std::printf("%2d s: the beacon is off\n", seconds(ex));
}
```

<!-- output: examples/executor_beacon.out -->
```text
 1 s: position sent
11 s: position sent
21 s: no position: network unreachable
26 s: no position: network unreachable
31 s: no position: network unreachable
36 s: no position: network unreachable
41 s: position sent
45 s: landed
45 s: the beacon is off
```

The pause is below the `catch`, since C++ allows no `co_await` inside one. It is there for
the good case and for the bad: a loop that tries again at once would never let the others
in.

## Know what it allocates

<!-- example: examples/executor_cost.cpp#tasks -->
```cpp
task<void> blink(std::allocator_arg_t, counting_frames&, exec::executor& ex, int times) {
  for (int i = 0; i < times; ++i)
    co_await ex.sleep_for(time::seconds(1));
}

task<void> thousand_lamps(exec::executor& ex) {
  counting_frames frames; // counts, and passes each request on to the default pool
  exec::task_scope lamps(ex);
  const auto before = allocations();
  for (int i = 0; i < 1000; ++i) // without memory, the program ends here
    if (!lamps.spawn(blink(std::allocator_arg, frames, ex, 100)))
      std::puts("no memory for a lamp");
  const auto started = allocations();
  co_await lamps.join();
  std::printf("to start 1000 tasks:   %llu allocations, %zu bytes for each task\n",
              started - before, frames.largest);
  std::printf("to wake them 100 times: %llu allocations\n", allocations() - started);
}
```

With GCC 14 in this repository's debug build, and with Clang 20 in its optimized one:

<!-- output: examples/executor_cost.gcc.out -->
```text
to start 1000 tasks:   2000 allocations, 232 bytes for each task
to wake them 100 times: 0 allocations
the executor itself:   168 bytes
```

<!-- output: examples/executor_cost.clang.out -->
```text
to start 1000 tasks:   2000 allocations, 176 bytes for each task
to wake them 100 times: 0 allocations
the executor itself:   168 bytes
```

- **Where does it allocate?** Where a task starts, twice: the frame of your coroutine and
  a small one of `spawn`, which is not in the bytes above. Sleeping, waking, limits and
  tokens allocate nothing. What they need lies in the frame of the task that waits.
  `when_any` and `exec::when_all` take one frame of their own and two for each task,
  before Clang, optimizing, puts most of them into others.
- **How large is a task?** What you declare in it, 104 bytes for a sleep, and what the
  compiler adds, as above. The guide of
  [`coro`](../../core/coro/USAGE.md#know-what-it-allocates) shows how to measure one and
  how to put frames into memory of your own.
- **How long does a switch take?** From one ready task to the next, 11 nanoseconds,
  measured on a Core i7-4810MQ of 2.8 GHz with Clang 20.

There is no limit on how many tasks can sleep, other than the memory for them.

## When it goes wrong

When one of several tasks fails, the others should often stop. Here an engine is tried for
ten seconds, unless it fails or is told to stop:

<!-- example: examples/executor_engines.cpp#engine -->
```cpp
task<void> try_engine(exec::executor& ex, engine tried, io::cancel_token stop) {
  for (int second = 1; second <= 10; ++second) {
    if (!co_await ex.sleep_for(time::seconds(1), stop)) {
      std::printf("%2d s: engine %d shut down\n", seconds(ex), tried.number);
      co_return;
    }
    if (second == tried.fails_after)
      raise<io_failure>(errc::io_failure);
  }
  std::printf("%2d s: engine %d is fine\n", seconds(ex), tried.number);
}
```

The `when_all` of the first program lets the others run to their end and throws after
that. The one in `exec` takes a switch first and throws it as soon as a task fails. Once
all have ended, you get the exception of the task that failed first:

<!-- example: examples/executor_engines.cpp#three -->
```cpp
task<bool> try_three(exec::executor& ex, engine left, engine middle, engine right) {
  io::cancel_source shut_down;
  try {
    co_await exec::when_all(shut_down, try_engine(ex, left, shut_down.token()),
                            try_engine(ex, middle, shut_down.token()),
                            try_engine(ex, right, shut_down.token()));
  } catch (const failure& e) { // each has ended by now
    std::printf("%2d s: no launch: %s\n", seconds(ex), e.what());
    co_return false;
  }
  co_return true;
}
```

When you know only at run time how many there are, take a `task_scope`. It starts as many
as you like, `join` waits for all, and it has a switch of its own:

<!-- example: examples/executor_engines.cpp#any -->
```cpp
task<bool> try_all(exec::executor& ex, const std::vector<engine>& engines) {
  exec::task_scope trial(ex);
  bool started = true;
  try {
    for (const engine& each : engines)
      started = trial.spawn(try_engine(ex, each, trial.token())) && started;
  } catch (...) { // no memory for one more
    started = false;
  }
  if (!started)
    trial.cancel();
  try {
    co_await trial.join(); // until each has ended, however it ended
  } catch (const failure& e) {
    std::printf("%2d s: no launch: %s\n", seconds(ex), e.what());
    co_return false;
  }
  co_return started;
}
```

On Monday the second of three engines fails after four seconds. On Tuesday there are four,
and all are fine:

<!-- output: examples/executor_engines.out -->
```text
 4 s: engine 3 shut down
 4 s: engine 1 shut down
 4 s: no launch: I/O failure
14 s: engine 1 is fine
14 s: engine 4 is fine
14 s: engine 2 is fine
14 s: engine 3 is fine
14 s: ready
```

**Between the first `spawn` and `join`, no exception may leave the function:** the scope
would be gone while its tasks are running, and the program ends. A call like
`try_engine(...)` can throw, since it needs memory for its frame and copies what you pass,
hence the first `catch`.

What else can happen, by what you see:

- **`exception escaped the detached task beacon (N3vtr18connection_failureE)`**, and the
  program is over. A task given to `spawn` or `run` threw, and there is nobody to catch
  it. You see its name, or `exec::run`, and the type as the compiler writes it. Catch in
  the task, as the beacon does.
- **`assertion failed: ready_.empty() && timers_.empty()`**, or **`regs_.empty()`**. The
  executor or a `cancel_source` was destroyed while a task still needed it. Stop them,
  then `drain`.
- **`assertion failed: live_ == 0`**. A `task_scope` was left without `join`. `drain` does
  not wait for the tasks of a scope.
- **Nothing, for ever.** Every task waits and nothing can wake them. `this_machine` says
  so and exits. A program with sockets cannot know it: somebody may still call.
- **A task does not notice what another thread did.** An executor, its tasks, sources and
  tokens belong to one thread, and no other may call them, not even `request_cancel()`.
  What comes from outside, such as a key or a signal, has to come through `poll` and
  `wait` of your machine. The one call for other threads is `irq_line::raise`, in
  `<vtr/exec/interrupt.hpp>`, and your `wait` has to wake up for it.
- **Everything is slow in fits.** A task computes, and nobody else gets a turn. To find
  out, set a threshold. To cure it, step aside with `yield`. Two courses are computed
  here, each beside a task that wants to read a gauge every millisecond:

<!-- example: examples/executor_stall.cpp#courses -->
```cpp
task<void> selfish_course(exec::executor&, bool& done) {
  for (int step = 0; step < 20; ++step)
    compute(time::milliseconds(10));
  done = true;
  co_return;
}

task<void> polite_course(exec::executor& ex, bool& done) {
  for (int step = 0; step < 20; ++step) {
    compute(time::milliseconds(10));
    co_await ex.yield(); // whoever is ready goes first
  }
  done = true;
}
```

<!-- example: examples/executor_stall.cpp#main -->
```cpp
exec::executor ex{time::clock_ref(machine)};
ex.set_stall_threshold(time::milliseconds(150)); // count each step that takes longer
exec::run(ex, exec::loop_config{.ready_budget = 1}, two_flights(ex), machine);
std::printf("steps over 150 ms: %s\n", ex.stats().stalls > 0 ? "yes" : "no");
```

<!-- output: examples/executor_stall.out -->
```text
selfish: the gauge was read once
polite: the gauge was read all the time
steps over 150 ms: yes
```

The threshold counts, and a function that you pass as its second argument is called with
the time of each long step, so that you can stop there with a debugger. What a task does
before its first wait is not counted.

`ready_budget` is part of the cure. It says how many steps the tasks may take before the
executor looks at clocks and sockets again, and unless you say otherwise that is 64. A
task that yields alone uses up all of them: with steps of 5 ms, a timer can go off 320 ms
late. With 1, the executor looks after each step, which costs a program with sockets a
question to the system each time. A wait whose time is already past does not step aside at
all, so `sleep_for(time::nanoseconds(1))` is no cure.

## Testing your program

A test does not wait. Let your code take the executor, as `open_in_time` does, and give it
the simulator's clock. Here every five seconds pass at once, and at the same number of
nanoseconds each time:

<!-- example: examples/executor_valve_test.cpp#test -->
```cpp
struct valve_case {
  const char* name;
  int turns;
  int stop_after; // seconds
  bool opens;
  int seconds; // how long it takes
};

task<void> keep(task<bool> work, bool& result) { result = co_await std::move(work); }

void check(const valve_case& c) {
  sim::world world;
  sim::virtual_clock clock(world);
  io::cancel_source stop;
  exec::executor ex{time::clock_ref(clock)};
  world.after(time::seconds(c.stop_after), [&] { stop.request_cancel(); });
  world.after(time::seconds(3600), [] { // no test lasts an hour: something never ends
    std::puts("stuck");
    std::exit(1);
  });

  bool open = false;
  exec::run(ex, keep(open_in_time(ex, c.turns, stop.token()), open), world);
  const auto took = world.now() - time::instant{};
  const bool right = open == c.opens && took == time::seconds(c.seconds);
  std::printf("%-22s %s\n", c.name, right ? "ok" : "WRONG");
}
```

<!-- example: examples/executor_valve_test.cpp#cases -->
```cpp
check({"opens in four turns", 4, never, true, 4});
check({"needs one too many", 5, never, false, 5}); // at five seconds sharp, the limit wins
check({"stopped after two", 3, 2, false, 2});
```

<!-- output: examples/executor_valve_test.out -->
```text
opens in four turns    ok
needs one too many     ok
stopped after two      ok
```

Keep the line with `world.after`. When every task waits for something that never comes,
the simulated clock stands still and `run` never returns. The hour gives it somewhere to
jump to, so that the test ends and says what happened. A task that yields for ever still
hangs it, since the clock moves only when all wait: a time limit in the test runner helps
there. Link `vtr::simulation`, whose
[guide](../simulation/USAGE.md) also has networks that lose packets.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's servers, drivers and boards all run on it, with an operating system and without. The
tasks themselves read well, and they cost little. What surrounds them, the start, the end
and a time limit, still takes more lines and more care than it should.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `struct this_machine {` breaks 1: a program with timers and nothing else has to bring
  its own clock and its own sleep. Wanted: `exec::run(launch);`, on Linux, on Windows and
  on a board.
- `exec::executor ex{time::clock_ref(machine)};` breaks 1: the machine is handed over
  twice, once wrapped. Wanted: `exec::executor ex(machine);`.
- `const vtr::exec::executor::deadline limit(ex, give_up.source(),` breaks 1: a time limit
  takes a source, a deadline and a token. Wanted:
  `co_await exec::within(ex, seconds(5), [&](auto stop) { return open_valve(ex, 3, stop); })`.
- `co_await exec::when_any(over, listen(ex, ground_after, go, over.token()),` breaks 2:
  the winner is a number, also when it was only stopped, and its result is lost. Wanted:
  `when_any` over tasks with results, which gives the winner's.
- `task<void> keep(task<bool> work, bool& result) { result = co_await std::move(work); }`
  breaks 1: `run` takes only a `task<void>`. Wanted:
  `const bool open = exec::run(ex, open_in_time(ex, turns), world);`.
- `exec::drain(ex, world); // returns when the beacon is off, too` breaks 2: whoever
  forgets this line gets an assertion about `timers_`. Wanted: an executor that names the
  tasks still running.
- `} catch (...) { // no memory for one more` breaks 5: this `catch` is
  there only because a scope must not be left by a throw. Wanted: a scope that stops its
  tasks and waits for them, however it is left.
- `co_await ex.yield(); // whoever is ready goes first` breaks 5: with the usual budget it
  lets no timer and no socket in. Wanted: a `yield` that does.
- `world.after(time::seconds(3600), [] { // no test lasts an hour: something never ends`
  breaks 5: without it, a test in which nothing can go on never ends. Wanted: a `run` that
  reports it.
- Held by the release check: `vtr/exec/event_loop.hpp loop_config`.
- Held by the release check: `tests/timer_owner_test.cpp`.
