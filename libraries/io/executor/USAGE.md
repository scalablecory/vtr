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
#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/this_machine.hpp>

using namespace vtr;

task<void> count_down(exec::executor& ex) {
  for (const int left : {3, 2, 1}) {
    std::printf("%d\n", left);
    co_await ex.sleep_for(200_ms);
  }
}

task<int> fill_tank(exec::executor& ex) {
  int percent = 0;
  co_await ex.sleep_for(100_ms); // the valve opens
  for (const int more : {30, 30, 38}) {
    percent += more;
    std::printf("    the tank is at %d %%\n", percent);
    co_await ex.sleep_for(200_ms);
  }
  co_return percent;
}

task<void> launch(exec::executor& ex) {
  const auto [counted, percent] = co_await when_all(count_down(ex), fill_tank(ex));
  std::printf("lift-off, with a tank of %d %%\n", percent);
}

int main() { exec::run(launch); }
```

<!-- output: examples/executor_launch.out -->
```text
3
    the tank is at 30 %
2
    the tank is at 60 %
1
    the tank is at 98 %
lift-off, with a tank of 98 %
```

`exec::run` runs `launch` and all that it starts, and returns when everything has ended.
What `launch` returns, `run` returns, and what it throws comes out of `run`. The executor
`ex` is made by `run`: it knows the time, and whose turn it is.

`co_await` is where a task steps aside: `sleep_for` lets the others go on for that long.
Between two `co_await`s nobody else runs, so the two can share a variable without a lock.
`when_all` starts both, goes on when both are done, and gives what each of them returned.
Tasks that are due at the same moment go on in no particular order.

Link `vtr::executor`. This guide uses:

| Header | for |
|---|---|
| `<vtr/exec/this_machine.hpp>` | `run(launch)`, and `run(m, launch)` with a ring or a port, on Linux and Windows |
| `<vtr/exec/launch.hpp>` | `run(machine, launch)`, on a machine with a clock of its own: a board, a simulated world |
| `<vtr/io/within.hpp>` | a time limit |
| `<vtr/exec/when_any.hpp>` | `when_any` and `first_answer` |
| `<vtr/exec/when_all.hpp>` | all of several, and a failure stops the others |
| `<vtr/exec/with_scope.hpp>` | as many as you like |
| `<vtr/core/failure.hpp>` | `failure` and `raise` |
| `<vtr/sim/world.hpp>` | the simulated clock, from `vtr::simulation` |

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## With real sockets

What does a lamp cost? We ask a shop over TCP, wait for one no longer than we like, and
then ask three at once. The shops are in the same program, so that you can run it.

`run` takes the machine to run on as its first argument, and gives it to your task as the
second. Here that is a ring of [`uring`](../../../hal/linux/uring/README.md) on Linux and
a port of [`iocp`](../../../hal/windows/iocp/USAGE.md) on Windows. The two have the same
calls, so the rest of the program is one text:

<!-- example: examples/executor_shop.cpp#machine -->
```cpp
#ifdef _WIN32
#include <vtr/iocp/net.hpp>
namespace net = vtr::iocp;
using machine = net::port;
#else
#include <vtr/uring/net.hpp>
namespace net = vtr::uring;
using machine = net::ring;
#endif
```

<!-- example: examples/executor_shop.cpp#ask -->
```cpp
// What the shop at that address answers; nothing when `stop` came first.
task<std::optional<lease>> ask(machine& m, io::ipv4_endpoint shop, io::cancel_token stop) {
  auto stream = co_await net::connect(m, shop, stop); // throws when nobody is there
  if (!stream)
    co_return std::nullopt;
  const auto sent = co_await stream->write(said("a lamp?"), stop);
  if (!sent.status)
    co_return std::nullopt;
  auto got = co_await stream->read(empty(), stop);
  if (!got.status)
    co_return std::nullopt;
  co_return std::move(got.buffer);
}
```

`said` and `empty` take a buffer from a pool, the one with the letters in it and the other
to read into. A `lease` is such a buffer: it goes to the socket and comes back in the
result.

Each step takes `stop`, a token through which somebody can call the question off. A step
that was called off says so in its result, and `ask` then has no answer. What went wrong
is thrown, such as a shop where nobody opens.

<!-- example: examples/executor_shop.cpp#shopping -->
```cpp
task<void> go_shopping(exec::executor& ex, machine& m, io::ipv4_endpoint quick,
                       io::ipv4_endpoint slow) {
  show("the quick shop",
       co_await io::within(ex, 5_s, [&](auto stop) { return ask(m, quick, stop); }));
  show("the slow shop",
       co_await io::within(ex, 50_ms, [&](auto stop) { return ask(m, slow, stop); }));

  const auto first = co_await exec::first_answer([&](auto stop) { return ask(m, nobody, stop); },
                                                 [&](auto stop) { return ask(m, slow, stop); },
                                                 [&](auto stop) { return ask(m, quick, stop); });
  show("the first of three", first.value);
}
```

`io::within` gives a call five seconds, or fifty milliseconds. It makes the token, asks
for a stop when the time is up, and gives what the call gave. `exec::first_answer` puts
the question to all three and takes the first answer. Then it asks the others to stop. The
shop where nobody opens throws, and that ends only its own part.

<!-- example: examples/executor_shop.cpp#town -->
```cpp
task<void> town(exec::executor& ex, machine& m) {
  auto quick = net::tcp_listener::listen(m, {here, 0}); // 0: any free port
  auto slow = net::tcp_listener::listen(m, {here, 0});
  co_await exec::when_any(
      [&](auto) { return go_shopping(ex, m, quick.local_endpoint(), slow.local_endpoint()); },
      [&](auto stop) { return keep_shop(ex, quick, 5_ms, "9 euros", stop); },
      [&](auto stop) { return keep_shop(ex, slow, 10_s, "7 euros", stop); });
  std::puts("the shops are closed");
}
```

`exec::when_any` is for work beside a service: when one of them ends, here the shopping,
it asks the others to stop. It goes on when they have, so `quick` and `slow` are in
nobody's hands when `town` ends. With a `machine m`, `main` calls `exec::run(m, town)`.
The ring has to be opened first, `m.init()`, as
[`executor_shop.cpp`](examples/executor_shop.cpp) does.

<!-- output: examples/executor_shop.out -->
```text
the quick shop: 9 euros
the slow shop: no answer
the first of three: 9 euros
the shops are closed
```

## Stop waiting after five seconds

A valve that needs one turn a second:

<!-- example: examples/valve.hpp#valve -->
```cpp
// True when the valve is open, false when `stop` came first.
inline vtr::task<bool> open_valve(vtr::exec::executor& ex, int turns, vtr::io::cancel_token stop) {
  for (int turn = 0; turn < turns; ++turn)
    if (!co_await ex.sleep_for(vtr::time::seconds(1), stop)) // the wait was cut short
      co_return false;
  co_return true;
}

// The same, but for five seconds at most.
inline vtr::task<bool> open_in_time(vtr::exec::executor& ex, int turns,
                                    vtr::io::cancel_token stop = {}) {
  co_return co_await vtr::io::within(ex, vtr::time::seconds(5), stop, [&](auto stop_or_late) {
    return open_valve(ex, turns, stop_or_late);
  });
}
```

A time limit asks, it does not force. It reaches the waits that were given the token, and
no others, and **`within` goes on only when the call has ended**: one that ignores its
token takes as long as it likes. Such a sleep ends at once and says so: an `if` around it
is true when it slept to its end. So pass the token on to all that you call, and look at
the answer. When a call ends at the very moment of its limit, either may win. A task that
computes for long between its waits notices a limit late; what to do is
[further down](#when-it-goes-wrong).

What `within` is given has to be able to say no: a `bool`, a `std::optional`, or a result
with an error in it, as those of vtr's sockets. For a `task<void>`, `within` itself
answers, with `true` when the task ended before it was asked to. A `task<int>` does not
compile, and the message says what to return instead.

The `stop` in front of the lambda is optional. With it, whoever calls `open_in_time` can
end it before its time.

### The first of several

There are two calls, for two uses:

| | `when_any` | `first_answer` |
|---|---|---|
| is for | work beside a service | one question put to several |
| a task returns | it wins, and the others are asked to stop | the same |
| it returns a no: `false`, an empty optional, an error | it wins too, with that | the others go on |
| it throws | the others are asked to stop, and you get the exception | the others go on; you get the first exception when nobody has an answer |

Whose word do we hear first, the ground's or the crew's?

<!-- example: examples/executor_limit.cpp#race -->
```cpp
// Stands in for a radio: what was said, or nothing when `stop` came first.
task<std::optional<const char*>> listen(exec::executor& ex, time::duration after, const char* word,
                                        io::cancel_token stop) {
  if (!co_await ex.sleep_for(after, stop))
    co_return std::nullopt;
  co_return word;
}

task<void> hear_one(exec::executor& ex, time::duration crew_takes) {
  const auto heard =
      co_await exec::first_answer([&](auto stop) { return listen(ex, 4_s, "go", stop); },
                                  [&](auto stop) { return listen(ex, crew_takes, "hold", stop); });
  if (heard)
    std::printf("%2d s: %s says %s\n", seconds(ex), heard.index == 0 ? "ground" : "the crew",
                *heard.value);
}
```

What you get says who it was (`index`, 0 for the first in the list) and what they said
(`value`), and an `if` around it asks whether there was an answer at all. When the tasks
return different types, `value` is a `std::variant`.

Like a limit, both wait until each task has ended, so a loser that ignores its token holds
you up. A morning with a good valve and a bad one, and with a silent crew and a quick one:

<!-- example: examples/executor_limit.cpp#morning -->
```cpp
for (const int turns : {3, 60}) {
  const bool open = co_await open_in_time(ex, turns);
  std::printf("%2d s: %s\n", seconds(ex), open ? "the valve is open" : "the valve is stuck");
}
for (const time::duration crew_takes : {90_s, 2_s})
  co_await hear_one(ex, crew_takes);
```

<!-- output: examples/executor_limit.out -->
```text
 3 s: the valve is open
 8 s: the valve is stuck
12 s: ground says go
14 s: the crew says hold
```

This program and the next ones run on a simulated clock, `exec::run(world, morning)` with
a `sim::world world`, which jumps to whatever comes next. That is why their times are
exact, and why they are done at once.

### Something that knows only callbacks

A gauge comes with a library of its own: it takes a function, and calls it when it has
measured. `exec::callback` waits for that call or for `stop`, whichever comes first, so a
limit and a race work around it as around a sleep:

<!-- example: examples/executor_gauge.cpp#pressure -->
```cpp
auto pressure(exec::executor& ex, gauge& tank, io::cancel_token stop) {
  return exec::callback<int>(ex, stop, [&](auto done) {
    const int id = tank.read_async([done](int bar) { done(bar); });
    return [&tank, id]() noexcept { tank.forget(id); }; // when `stop` comes first
  });
}

task<void> check(exec::executor& ex, gauge& tank) {
  const io::result<int> bar =
      co_await io::within(ex, 2_s, [&](auto stop) { return pressure(ex, tank, stop); });
  if (bar)
    std::printf("%d s: %d bar\n", seconds(ex), *bar);
  else
    std::printf("%d s: no reading, %d still asked\n", seconds(ex), tank.waiting());
}
```

<!-- output: examples/executor_gauge.out -->
```text
1 s: 210 bar
3 s: no reading, 0 still asked
```

What the lambda returns takes the question back when the stop comes first, and may be left
out when the library has no such call: a late `done` does nothing. `done.fail(...)` is
thrown from the await. `done` is called on the executor's thread; from an interrupt
handler, use an `exec::interrupt_source`. The rest is in
[`vtr::coro`'s guide](../../core/coro/USAGE.md), whose `vtr::callback` is the same without
an executor and a stop.

## Leave something running, and stop it in the end

A beacon tells the ground where you are, every ten seconds, for as long as you fly. It is
work beside a service, so `when_any` stops it when the flight is over:

<!-- example: examples/executor_beacon.cpp#flight -->
```cpp
task<void> fly(exec::executor& ex) {
  co_await ex.sleep_for(45_s);
  std::printf("%2d s: landed\n", seconds(ex));
}

task<void> flight(exec::executor& ex) {
  co_await exec::when_any([&](auto) { return fly(ex); },
                          [&](auto stop) { return beacon(ex, stop); });
}
```

A service should not end because its radio does. The beacon catches every `failure`, which
all of vtr's own exceptions are, and waits before it tries again. If a step of yours can
throw something else, such as `std::bad_alloc`, catch `std::exception`:

<!-- example: examples/executor_beacon.cpp#beacon -->
```cpp
task<void> beacon(exec::executor& ex, io::cancel_token stop) {
  time::duration pause;
  do {
    pause = 9_s;
    try {
      co_await send_position(ex, stop);
      std::printf("%2d s: position sent\n", seconds(ex));
    } catch (const failure& e) { // the radio, or no memory
      std::printf("%2d s: no position: %s\n", seconds(ex), e.what());
      pause = 4_s; // sooner than usual
    }
  } while (co_await ex.sleep_for(pause, stop)); // until the wait is cut short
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

There is also `ex.spawn(task)`, which starts a task that nobody waits for. It is right for
one that ends by itself and catches what it throws. `run` waits for it before it returns,
so a loop that nobody stops keeps the program running. `spawn` does not throw when there
is no memory: it returns `false`, and the task never began. So look at what it returns.

A library that gives something back after a pause, such as a connection that it kept, uses
an `exec::quiet_timer` (`vtr/exec/quiet_timer.hpp`): it is due like every other timer, but
no program has to wait for it at its end.

## Know what it allocates

<!-- example: examples/executor_cost.cpp#tasks -->
```cpp
task<void> blink(std::allocator_arg_t, counting_frames&, exec::executor& ex, int times) {
  for (int i = 0; i < times; ++i)
    co_await ex.sleep_for(1_s);
}

task<void> thousand_lamps(exec::executor& ex) {
  counting_frames frames; // counts, and passes each request on to the default pool
  const auto before = allocations();
  unsigned long long started = 0;
  co_await exec::with_scope([&](exec::open_scope& lamps) {
    for (int i = 0; i < 1000; ++i)
      lamps.start(blink(std::allocator_arg, frames, ex, 100));
    started = allocations();
  });
  std::printf("to start 1000 tasks:   %llu allocations, %zu bytes for each task\n",
              started - before, frames.largest);
  std::printf("to wake them 100 times: %llu allocations\n", allocations() - started);
}
```

With GCC 14 in this repository's debug build, and with Clang 20 in its optimized one:

<!-- output: examples/executor_cost.gcc.out -->
```text
to start 1000 tasks:   2000 allocations, 264 bytes for each task
to wake them 100 times: 0 allocations
within, of a sleep:    0 allocations
within, of a task:     1 allocations
when_all, of 2 tasks:  4 allocations
when_any, of 2 tasks:  4 allocations
the executor itself:   176 bytes
```

<!-- output: examples/executor_cost.clang.out -->
```text
to start 1000 tasks:   2000 allocations, 208 bytes for each task
to wake them 100 times: 0 allocations
within, of a sleep:    0 allocations
within, of a task:     1 allocations
when_all, of 2 tasks:  4 allocations
when_any, of 2 tasks:  4 allocations
the executor itself:   176 bytes
```

- **Where does it allocate?** Where a task starts: the frame of your coroutine, and for a
  task in a scope, a race or a `when_all`, a small one around it, which is not in the
  bytes above. Sleeping, waking, limits and tokens allocate nothing. What they need
  lies in the frame of the task that waits.
- **How large is a task?** What you declare in it, 104 bytes for a sleep, and what the
  compiler adds, as above. The guide of
  [`coro`](../../core/coro/USAGE.md#know-what-it-allocates) shows how to measure one and
  how to put frames into memory of your own.
- **How long does a switch take?** From one ready task to the next, about 11 nanoseconds,
  measured on a Core i7-4810MQ of 2.8 GHz with Clang 20. When nobody else is ready, a
  `yield` also looks at the clock and the sockets, and is 146 instructions in place
  of 64.

There is no limit on how many tasks can sleep, other than the memory for them.

## When it goes wrong

When one of several tasks fails, the others should often stop. Here an engine is tried for
ten seconds, unless it fails or is told to stop:

<!-- example: examples/executor_engines.cpp#engine -->
```cpp
task<void> try_engine(exec::executor& ex, engine tried, io::cancel_token stop) {
  for (int second = 1; second <= 10; ++second) {
    if (!co_await ex.sleep_for(1_s, stop)) {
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
that. The one in `exec` gives each a token, and asks the others to stop as soon as one
fails. Once all have ended, you get the exception of the task that failed first:

<!-- example: examples/executor_engines.cpp#three -->
```cpp
task<void> monday(exec::executor& ex) {
  try {
    co_await exec::when_all([&](auto stop) { return try_engine(ex, {1}, stop); },
                            [&](auto stop) { return try_engine(ex, {2, 4}, stop); },
                            [&](auto stop) { return try_engine(ex, {3}, stop); });
    std::puts("monday: ready");
  } catch (const failure& e) { // each has ended by now
    std::printf("monday: no launch: %s\n", e.what());
  }
}
```

When you know only at run time how many there are, open a scope. `start` starts a task
in it, and `with_scope` goes on when all of them have ended:

<!-- example: examples/executor_engines.cpp#any -->
```cpp
task<void> tuesday(exec::executor& ex, const std::vector<engine>& engines) {
  co_await exec::with_scope([&](exec::open_scope& trial) {
    for (const engine& each : engines)
      trial.start(try_engine(ex, each, trial.token()));
  });
  std::puts("tuesday: ready");
}
```

The first failure asks the others to stop here too, also one of the lambda itself, such as
no memory for one more. So a scope cannot be left with a task running in it. The lambda
may return a task, which goes on starting others, as a server does for each customer.

On Monday the second of three engines fails after four seconds. On Tuesday there are four,
and all are fine:

<!-- output: examples/executor_engines.out -->
```text
 4 s: engine 3 shut down
 4 s: engine 1 shut down
monday: no launch: I/O failure
14 s: engine 1 is fine
14 s: engine 4 is fine
14 s: engine 2 is fine
14 s: engine 3 is fine
tuesday: ready
```

What else can happen, by what you see:

- **`exec::run: the program threw "...", and 1 spawned task(s) still run that nobody can
  stop`**, and the program is over. Your task threw while something that it had given to
  `ex.spawn` was running. Start that in `exec::with_scope`, and `run` throws the exception
  to its caller instead.
- **`exception escaped the detached task beacon (N3vtr18connection_failureE)`**, and the
  program is over. A task given to `ex.spawn` threw, and there is nobody to catch it. You
  see the name that you gave it, and the type as the compiler writes it. Catch in the
  task, as the beacon does, or start it in a scope.
- **`exec::run: every task waits for something that cannot come`**. That is how
  `run(launch)`, which has only the time to wait for, says it, and in a test the simulator
  says what waits. A program with sockets cannot know it, and waits for ever: somebody may
  still call.
- **It does not end, although `launch` has.** `run` waits for what `ex.spawn` started.
- **A limit comes, and nothing happens.** The call does not listen to its token. See
  which wait in it has none.
- **The program ends when you destroy a task.** A coroutine in the middle of reading or
  writing a stream must not be destroyed. Ask it to stop, and wait until it has.
- **A `vtr::out_of_space`.** There was no memory for a task. It is thrown where the task
  was to start, and what was to start has not. Only `ex.spawn` says it with a `false`.
- **A task does not notice what another thread did.** An executor, its tasks, sources and
  tokens belong to one thread, and no other may call them, not even `request_cancel()`.
  What comes from outside, such as a key or a signal, has to come through the machine: a
  ring or a port can wait for it. The one call for other threads is
  `interrupt_source::raise`, in `<vtr/exec/interrupt.hpp>`, and the machine has to wake up
  for it.
- **Everything is slow in fits.** A task computes, and nobody else gets a turn. To find
  out, set a threshold. To cure it, step aside with `yield`. Two courses are computed
  here, each beside a task that wants to read a gauge every millisecond:

<!-- example: examples/executor_stall.cpp#courses -->
```cpp
task<void> selfish_course(exec::executor&, bool& done) {
  for (int step = 0; step < 20; ++step)
    compute(10_ms);
  done = true;
  co_return;
}

task<void> polite_course(exec::executor& ex, bool& done) {
  for (int step = 0; step < 20; ++step) {
    compute(10_ms);
    co_await ex.yield(); // first the others, the clock and the sockets
  }
  done = true;
}
```

<!-- example: examples/executor_stall.cpp#main -->
```cpp
task<void> two_flights(exec::executor& ex) {
  ex.set_stall_threshold(150_ms); // count each step that takes longer
  co_await ex.yield();            // the first step is not counted
  co_await fly(ex, "selfish", selfish_course);
  co_await fly(ex, "polite", polite_course);
  std::printf("steps over 150 ms: %s\n", ex.stats().stalls > 0 ? "yes" : "no");
}
```

<!-- output: examples/executor_stall.out -->
```text
selfish: the gauge was read once
polite: the gauge was read all the time
steps over 150 ms: yes
```

The threshold counts, and a function that you pass as its second argument is called with
the time of each long step, so that you can stop there with a debugger. What a task does
before its first wait is not counted. Begin a task with `co_await ex.yield()` to have all
of it counted.

A `yield` lets the tasks that are ready have one step each, 64 at most, and then the
executor looks at the clock and the sockets. A task that wakes then goes behind those that
are ready. So a timer can be late by two steps of everybody who computes: with steps of
5 ms, a sleep of 1 ms takes 9 ms beside one such task, and 99 beside ten. Many of them at
once need shorter steps. A wait whose time is already past does not step aside
at all, so `sleep_for(1_ns)` is no cure.

## Testing your program

A test does not wait. Let your code take the executor, as `open_in_time` does, and run it
on a simulated world. Here every five seconds pass at once, and at the same number of
nanoseconds each time:

<!-- example: examples/executor_valve_test.cpp#test -->
```cpp
struct valve_case {
  const char* name;
  int turns;
  time::duration stop_after;
  bool opens;
  time::duration takes;
};

void check(const valve_case& c) {
  sim::world world;
  io::cancel_source stop;
  world.after(c.stop_after, [&] { stop.request_cancel(); });

  const bool open =
      exec::run(world, [&](exec::executor& ex) { return open_in_time(ex, c.turns, stop.token()); });
  const bool right = open == c.opens && world.now() == time::instant{} + c.takes;
  std::printf("%-22s %s\n", c.name, right ? "ok" : "WRONG");
}
```

<!-- example: examples/executor_valve_test.cpp#cases -->
```cpp
check({"opens in four turns", 4, never, true, 4_s});
check({"needs six turns", 6, never, false, 5_s}); // five would end with the limit: a toss-up
check({"stopped after two", 3, 2_s, false, 2_s});
```

<!-- output: examples/executor_valve_test.out -->
```text
opens in four turns    ok
needs six turns        ok
stopped after two      ok
```

When every task waits for something that never comes, the test ends with `nothing can
happen any more in the simulated world`, and says which sockets were waited for and since
when. A task that yields for ever hangs it, since the clock moves only when all wait: a
time limit in the test runner helps there. Link `vtr::simulation`, whose
[guide](../simulation/USAGE.md) also has networks that lose packets.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's servers, drivers and boards all run on it, with an operating system and without. The
start, a time limit and a race are a line each, on a simulated clock and on real sockets.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `if (!m.init()) {` breaks 1: a ring is made and then opened, and a port is not. Wanted:
  a ring that throws when the kernel gives none, so that `exec::run(m, town);` is all.
- `if (!sent.status)` breaks 2: each step on a socket is followed by a question whether it
  was stopped. Wanted: a way to say once that a stopped step ends the whole question.
- `static paged_buffer_pool<> buffers(256);` breaks 1: to say seven letters over a socket
  takes a pool of buffers and a copy into one of them. Wanted:
  `co_await stream->write("a lamp?", stop);`.
- `const auto [counted, percent] = co_await when_all(count_down(ex), fill_tank(ex));`
  breaks 2: a task that returns nothing has a place in the results too, and needs a name.
  Wanted: the results of those that have one.
- "Waiting for a signal, such as Ctrl-C" breaks 4: a server cannot be asked to end by the
  person in front of it. Wanted: `co_await exec::interrupted(ex)`, beside the service in a
  `when_any`.
- Held by the release check: `vtr/exec/event_loop.hpp loop_config`.
- Held by the release check: `tests/timer_owner_test.cpp`.
