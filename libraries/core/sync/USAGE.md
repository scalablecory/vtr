# sync: tasks that wait for one another

Your program does many things at once in coroutines, all on one thread. Sooner or later
two of them must agree: no more than two downloads at a time, one document on the printer,
a scanner that is faster than the disk. A `std::mutex` cannot help, because it would stop
the thread that everything runs on. With `vtr::sync` the task that has to wait steps
aside, and the others go on.

Between two `co_await`s nothing else runs on your thread, so data that you only touch
there needs none of this.

## A first program

Six pages have to come from a site that allows two requests at a time.

<!-- example: examples/sync_example.cpp -->
```cpp
// Six pages to download from a site that wants no more than two requests at a time.
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>

using namespace vtr;

task<void> download(exec::executor& ex, sync::semaphore& site, int page) {
  co_await site.acquire();
  co_await ex.sleep_for(time::milliseconds(100)); // stands in for the network
  std::printf("%d ms: page %d\n", static_cast<int>(ex.now().ns / 1'000'000), page);
  site.release();
}

task<void> download_all(exec::executor& ex) {
  sync::semaphore site(ex, 2);
  exec::task_scope pages(ex);
  for (int page = 1; page <= 6; ++page)
    pages.spawn(download(ex, site, page));
  co_await pages.join();
}

int main() {
  sim::world world; // a simulated clock, so that this program is done at once
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  exec::run(ex, download_all(ex), world);
}
```

<!-- output: examples/sync_example.out -->
```text
100 ms: page 1
100 ms: page 2
200 ms: page 3
200 ms: page 4
300 ms: page 5
300 ms: page 6
```

A semaphore holds a number, here 2. `acquire` takes one or waits until there is one, and
`release` gives it back, to the one who has waited longest if anybody does. A waiting task
costs no memory of its own: its place in the queue lies in its coroutine.

`exec` and `task` are from [`vtr::executor`](../../io/executor/README.md): an executor
runs the tasks, and a scope starts some and waits for all. `world` gives this program a
clock that jumps to the next thing that happens. Your program passes its event source
there, and `task`s stay as they are. Link `vtr::sync`, and `vtr::simulation` for the
clock.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Make the fast one wait for the slow one

A scanner reads a page in 10 ms and the disk needs 50 to save it. If the scanner just went
on, the pages would fill the memory. A `channel` has room for some, two here, and whoever
sends to a full one waits:

<!-- example: examples/sync_scanner.cpp#tasks -->
```cpp
struct page {
  int number;
};
using tray = sync::channel<page, 2>;

task<void> scan(exec::executor& ex, tray& out, int pages) {
  for (int number = 1; number <= pages; ++number) {
    co_await ex.sleep_for(time::milliseconds(10));
    co_await out.send(page{number});
    std::printf("%3d ms: page %d scanned\n", ms(ex), number);
  }
  out.close(); // no more pages
}

task<void> save(exec::executor& ex, tray& in) {
  while (const auto next = co_await in.receive()) {
    co_await ex.sleep_for(time::milliseconds(50));
    std::printf("%3d ms:    page %d saved\n", ms(ex), next->number);
  }
}

task<void> copy(exec::executor& ex) {
  tray between(ex);
  exec::task_scope both(ex);
  both.spawn(scan(ex, between, 6));
  both.spawn(save(ex, between));
  co_await both.join();
}
```

<!-- output: examples/sync_scanner.out -->
```text
 10 ms: page 1 scanned
 20 ms: page 2 scanned
 30 ms: page 3 scanned
 60 ms:    page 1 saved
 60 ms: page 4 scanned
110 ms:    page 2 saved
110 ms: page 5 scanned
160 ms:    page 3 saved
160 ms: page 6 scanned
210 ms:    page 4 saved
260 ms:    page 5 saved
310 ms:    page 6 saved
```

From the fourth page on, the scanner runs at the speed of the disk. `receive` gives an
empty `optional` when the channel is closed and nothing is left in it, so the loop ends by
itself. Several tasks may send, and several may receive. The room for the values is inside
the channel, and values are moved, so a `std::unique_ptr` or a `vtr::lease` can go through
one.

`ms(ex)` is a line of the example that turns `ex.now()` into milliseconds.

When there is only the news and no value, use an event, made like the semaphore,
`sync::event door(ex);`. Tasks `co_await door.wait()`, and `door.set()` lets them all go
on. It stays set, so whoever comes later goes straight through, until `door.reset()`.

## Keep something for yourself across a wait

Whoever prints has to wait after each page, and then others run. A `mutex` keeps the
printer until the document is done:

<!-- example: examples/printer.hpp#printer -->
```cpp
struct printer {
  sync::mutex free;
  std::string paper; // what came out
};

task<void> print(exec::executor& ex, printer& p, std::string document, time::duration page) {
  const auto mine = co_await p.free.lock();
  for (const char letter : document) {
    co_await ex.sleep_for(page); // other tasks run here
    p.paper += letter;
  }
} // `mine` ends, and the next document has the printer
```

<!-- example: examples/sync_printer.cpp#use -->
```cpp
task<void> morning(exec::executor& ex, printer& p) {
  exec::task_scope people(ex);
  people.spawn(print(ex, p, "report ", time::milliseconds(30)));
  people.spawn(print(ex, p, "tickets ", time::milliseconds(5)));
  people.spawn(print(ex, p, "map ", time::milliseconds(10)));
  co_await people.join();
}
```

<!-- output: examples/sync_printer.out -->
```text
report tickets map
```

The lock ends with `mine`, also when an exception leaves the task. **Give it a name.**
`co_await p.free.lock();` alone locks and unlocks on the same line and keeps nobody out.
Clang warns about it, GCC does not. Those who wait get it in the order they came.

## Hand something to another thread

All of the above is for one thread, and has no locks inside. Between two threads, or two
cores without an operating system, use the rings in `<vtr/sync/rings.hpp>`. Here a sound
thread tells a display how loud it is. It must never wait, so when the display is behind,
it leaves a level out:

<!-- example: examples/sync_levels.cpp#threads -->
```cpp
struct level {
  int number;
  float loudness;
};

vtr::sync::spsc_ring<level, 64> levels;
vtr::sync::wake_flag<> display_sleeps;
std::counting_semaphore<> bell(0);
std::atomic<bool> silence = false;
int left_out = 0;

void play() {
  for (int number = 1; number <= 100'000; ++number) {
    if (!levels.try_push(level{number, 0.5f}))
      ++left_out;
    if (display_sleeps.should_ring())
      bell.release();
  }
  silence = true;
  if (display_sleeps.should_ring())
    bell.release();
}

int main() {
  std::thread sound(play);
  int shown = 0, last = 0;
  bool in_order = true;
  const auto show = [&](level&& now) noexcept {
    in_order &= now.number > last;
    last = now.number;
    ++shown;
  };

  while (!silence) {
    if (levels.drain(show) > 0)
      continue;
    display_sleeps.prepare_sleep();
    if (levels.empty() && !silence)
      bell.acquire();
    display_sleeps.awake();
  }
  sound.join();
  levels.drain(show);
  std::printf("shown or left out: %d, in order: %s\n", shown + left_out, in_order ? "yes" : "no");
}
```

<!-- output: examples/sync_levels.out -->
```text
shown or left out: 100000, in order: yes
```

An `spsc_ring` has one thread that pushes and one that takes, and an `mpsc_ring`, used in
the same way, has one that takes and any number that push. Their size is a power of two.
Neither waits: a push into a full ring says `false`, and leaves the value with you.
`drain` hands over what is there, 64 at most here, and says how many it was. What you give
it must not throw.

That nothing waits is why the thread that takes has to say when it goes to sleep.
`wake_flag` does this safely. After `prepare_sleep()` the display looks once more, and
whoever pushes, from any thread, rings the bell at most once for each sleep, not once for
each level. If the display then does not sleep, a ring may be left over, and it only makes
the next sleep end early. The bell is yours: a `std::counting_semaphore` here, an
interrupt on a board.

If your threads may wait, the standard has simpler tools: a `std::mutex` with a
`std::condition_variable`, whose queue can grow, a `std::counting_semaphore` for a number
of places, and `std::atomic::wait` for one value that changes.

## When it goes wrong

**Someone stops waiting.** Every wait but the mutex's takes a token, and whoever holds the
source of it can call the wait off:

<!-- example: examples/sync_phone.cpp#phone -->
```cpp
task<void> call(exec::executor& ex, sync::semaphore& line, const char* name,
                io::cancel_token hung_up = {}) {
  const auto connected = co_await line.acquire(hung_up);
  if (!connected) {
    std::printf("%d min: %s hangs up\n", minutes(ex), name);
    co_return;
  }
  std::printf("%d min: %s talks to the doctor\n", minutes(ex), name);
  co_await ex.sleep_for(time::seconds(5 * 60));
  line.release();
}

task<void> consulting_hour(exec::executor& ex) {
  sync::semaphore line(ex, 1);
  io::cancel_source grace_gives_up;
  exec::task_scope callers(ex);
  callers.spawn(call(ex, line, "Ada"));
  callers.spawn(call(ex, line, "Grace", grace_gives_up.token()));
  callers.spawn(call(ex, line, "Linus"));
  co_await ex.sleep_for(time::seconds(2 * 60));
  grace_gives_up.request_cancel();
  co_await callers.join();
}
```

<!-- output: examples/sync_phone.out -->
```text
0 min: Ada talks to the doctor
2 min: Grace hangs up
5 min: Linus talks to the doctor
```

The one who hung up took nothing, so it has nothing to release. For a time limit, let a
task sleep and then call `request_cancel()`, as here. If the wait has ended by then, that
does nothing. `<vtr/sync/sync.hpp>` brings the token and its source.

| | It says no with | When |
|---|---|---|
| `acquire`, `wait` | `io::error::canceled` | called off |
| `send` | `io::error::canceled`, `io::error::closed` | called off, or the channel was closed first. The value is lost |
| `receive` | an empty `optional` | called off, or closed and empty. `token.requested()` tells which |
| `try_acquire`, `try_receive` | `false`, an empty `optional` | they would have to wait |
| `try_send` | `false` | it would have to wait, or the channel is closed. The value is lost |

**Do not repeat `try_send` until it says yes**: on a closed channel it never does. Ask
`closed()`, and make the value anew for each try. A token that was called off before you
came does not stop an `acquire` that need not wait: you get your place, and must release
it.

`acquire`, `wait`, `send` and `receive` return and do not throw, and the compiler does not
warn when you ignore the answer. The scanner may ignore it, because it closes the channel
itself. Where someone else can, write `if (!sent)` after
`const auto sent = co_await out.send(...)`.

- **Two tasks wait for each other.** Nothing reports it. Take two mutexes in the same
  order everywhere.
- **A `release` is missing**, because a task threw between `acquire` and `release`. Then
  there is one less for ever. For a number of one, take a `mutex`, whose guard gives back
  by itself.
- **It is destroyed while someone waits.** The program ends with
  `vtr panic: assertion failed: list_.empty()`, and for a mutex that somebody holds with
  `a sync::mutex was destroyed while it was locked`. Once the waiting tasks were let go,
  by `set()`, `release()` or `close()`, you may destroy it, even if they have not run yet.
  But a task that has its place in a semaphore will want to `release()` it, so there let
  the scope that holds the tasks end first, as in all the programs here.
- **It is used from another thread or an interrupt handler.** Nothing notices, and the
  queues break. Use a ring for the one, and for the other `exec::interrupt_source`, the
  executor's way from a handler to a task.

## Testing your program

With a simulated clock a test can try a thousand mornings in which everybody comes at
another time. The seed decides the times, so a morning that fails, fails again:

<!-- example: examples/sync_printer_test.cpp#test -->
```cpp
using way_to_print = decltype(print)&; // with the lock or without

task<void> morning(exec::executor& ex, sim::world& world, printer& p, way_to_print print) {
  const auto a_while = [&] { return time::milliseconds(1 + int(world.random().below(20))); };
  exec::task_scope people(ex);
  for (const char* document : {"aaaa", "bbb", "cc"}) {
    co_await ex.sleep_for(a_while());
    people.spawn(print(ex, p, document, a_while()));
  }
  co_await people.join();
}

// Of 1000 mornings, those with each document in one piece, in the order they came.
int right(way_to_print print) {
  int whole = 0;
  for (std::uint64_t seed = 1; seed <= 1000; ++seed) {
    sim::world world(seed);
    sim::virtual_clock clock(world);
    exec::executor ex{time::clock_ref(clock)};
    printer office{sync::mutex(ex), {}};
    exec::run(ex, morning(ex, world, office, print), world);
    whole += office.paper == "aaaabbbcc";
  }
  return whole;
}

int main() {
  std::printf("with the lock %d of 1000, without it %d\n", right(print), right(print_at_once));
}
```

<!-- output: examples/sync_printer_test.out -->
```text
with the lock 1000 of 1000, without it 39
```

A few come out right without the lock too, which is why one try is no test. A test in
which tasks wait for each other ends with `nothing can happen any more in the simulated
world`. The world cannot say which tasks those are: look for the unlock or release that
is missing.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The tools for one thread are complete enough that vtr's own disk, card and web code uses
them. The rings carry the messages between cores in its multicore examples. The step from
one to the other is the rough one.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `site.release();` breaks 1: every way out of a task must release, an exception too, and
  the mutex has a guard for this. Wanted: `const auto turn = co_await site.acquire();`,
  which gives back by itself.
- `co_await out.send(page{number});` breaks 2: when the channel was closed, the page is
  gone and nothing says so. Wanted: the same line, and a warning from the compiler when
  the answer is not used.
- `const auto connected = co_await line.acquire(hung_up);` breaks 3: a mutex takes no
  token, so whoever waits for one cannot give up, and this program takes a semaphore of
  one instead. Wanted: `co_await line.lock(hung_up)`.
- `display_sleeps.prepare_sleep();` breaks 1: the display needs five lines in the right
  order to sleep without missing a level. Wanted: `levels.wait(bell)`.
- "an awaitable cross-core channel is not provided" breaks 4: a task cannot `co_await`
  what another thread sends. Wanted: a `channel` between two executors.
- Held by the release check: `tests/rings_test.cpp`.
