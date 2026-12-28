# sync: locks, limits and queues for coroutines that wait for one another

Your program does many things at once in coroutines, all on one thread. Sooner or later
two of them must agree: no more than two downloads at a time, one document on the printer,
a scanner that is faster than the disk. A `std::mutex` cannot help, because it would stop
the thread that everything runs on. With `vtr::sync` the task that has to wait steps
aside, and the others go on.

This is for a program written with `vtr::task` on the
[executor](../../io/executor/USAGE.md). Its [rings](#hand-something-to-another-thread) are
for any two threads.

Between two `co_await`s nothing else runs on your thread, so data that you only touch
there needs none of this.

## A first program

Six pages have to come from a site that allows two requests at a time.

<!-- example: examples/sync_example.cpp -->
```cpp
// Six pages to download from a site that wants no more than two requests at a time.
#include <cstdio>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>

using namespace vtr;

task<void> download(exec::executor& ex, sync::semaphore& site, int page) {
  const auto turn = co_await site.take(); // waits until fewer than two are at it
  co_await ex.sleep_for(100_ms);          // stands in for the network
  std::printf("%d ms: page %d\n", static_cast<int>(ex.now().ns / 1'000'000), page);
} // `turn` ends, and the next page has it

task<void> download_all(exec::executor& ex) {
  sync::semaphore site(ex, 2);
  co_await exec::with_scope([&](exec::open_scope& pages) {
    for (int page = 1; page <= 6; ++page)
      pages.start(download(ex, site, page));
  });
}

int main() {
  sim::world world; // a simulated clock, so that this program is done at once
  exec::run(world, download_all);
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

A semaphore holds a number, here 2. `take` takes one or waits until there is one. It goes
back when `turn` ends, also when an exception leaves the task, and the one who has waited
longest gets it. A wait allocates nothing: its place in the queue lies in the coroutine
that waits, and takes about a hundred bytes there (the
[README](README.md#limits-and-frames) has them all).

**Give the turn a name.** `co_await site.take();` alone takes and gives back in the same
statement and holds nobody up. GCC and Clang warn about such a line. They do not warn
about `auto&& turn = co_await site.take();`, whose `turn` is gone at the semicolon: write
`auto`.

`exec` and `task` are from [`vtr::executor`](../../io/executor/USAGE.md): `exec::run`
runs the program, and `with_scope` starts some tasks and waits for all. `world` gives this
program a clock that jumps to the next thing that happens. Leave it out,
`exec::run(download_all)`, and the program runs in real time. Link `vtr::sync`, and
`vtr::simulation` for the clock.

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
    co_await ex.sleep_for(10_ms);
    page next{number};
    if (!co_await out.send(next))
      co_return; // nobody saves any more, and `next` is still ours
    std::printf("%3d ms: page %d scanned\n", ms(ex), number);
  }
  out.close(); // no more pages
}

task<void> save(exec::executor& ex, tray& in) {
  while (const auto next = co_await in.receive()) {
    co_await ex.sleep_for(50_ms);
    std::printf("%3d ms:    page %d saved\n", ms(ex), next->number);
  }
}

task<void> copy(exec::executor& ex) {
  tray between(ex);
  co_await when_all(scan(ex, between, 6), save(ex, between));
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
itself. `send` says no when the channel was closed under it, and the compiler warns when
you do not ask. It moves from `next` only when it was sent, so otherwise you still have
it. To send a copy and keep your own, write `out.send(page(next))`. Several tasks may
send, and several may receive. The room for the values is inside the channel, and values
are moved, so a `std::unique_ptr` or a `vtr::lease` can go through one.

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
  sync::mutex one_at_a_time;
  std::string paper; // what came out
};

task<void> print(exec::executor& ex, printer& p, std::string document, time::duration page) {
  const auto mine = co_await p.one_at_a_time.lock();
  for (const char letter : document) {
    co_await ex.sleep_for(page); // other tasks run here
    p.paper += letter;
  }
} // `mine` ends, and the next document has the printer
```

<!-- example: examples/sync_printer.cpp#use -->
```cpp
task<void> morning(exec::executor& ex) {
  printer office{sync::mutex(ex), {}};
  co_await exec::with_scope([&](exec::open_scope& people) {
    people.start(print(ex, office, "report ", 30_ms));
    people.start(print(ex, office, "tickets ", 5_ms));
    people.start(print(ex, office, "map", 10_ms));
  });
  std::printf("%s\n", office.paper.c_str());
}
```

<!-- output: examples/sync_printer.out -->
```text
report tickets map
```

The lock ends with `mine`, as a turn does, and needs a name for the same reason. Those who
wait get it in the order they came.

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
vtr::sync::bell<std::binary_semaphore> bell;
int left_out = 0;

void play() {
  for (int number = 1; number <= 100'000; ++number) {
    if (!levels.try_push(level{number, 0.5f}))
      ++left_out;
    bell.ring(); // wakes the display if it sleeps
  }
  bell.close(); // silence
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

  while (levels.wait(bell)) // sleeps while there is nothing to show
    levels.drain(show);

  sound.join();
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

The bell is for the thread that takes: `levels.wait(bell)` sleeps until something is
there, and is `false` when the bell was closed and all is taken. No level is missed
between the look and the sleep. `ring` costs little while the display is awake, as it
wakes a thread only when one sleeps. Any number of threads may ring, each after its push;
close the bell once, when the last of them has rung, and keep it until they are gone.

On a board an interrupt is the bell. There is `wake_flag` for it: `prepare_sleep()`, one
more look into the ring, then the instruction that sleeps, and whoever pushed asks
`should_ring()`.

If your threads may wait, the standard has simpler tools: a `std::mutex` with a
`std::condition_variable`, whose queue can grow, a `std::counting_semaphore` for a number
of places, and `std::atomic::wait` for one value that changes.

## When it goes wrong

**Someone stops waiting.** Every wait takes a token that can call it off, so a time limit
goes around it in one line. Here it is around the wait alone, and not the talk:

<!-- example: examples/sync_phone.cpp#phone -->
```cpp
task<void> call(exec::executor& ex, sync::mutex& line, const char* name, time::duration patience) {
  const auto connected =
      co_await io::within(ex, patience, [&](auto hung_up) { return line.lock(hung_up); });
  if (!connected) {
    std::printf("%2d min: %s hangs up\n", minutes(ex), name);
    co_return;
  }
  std::printf("%2d min: %s talks to the doctor\n", minutes(ex), name);
  co_await ex.sleep_for(5_min);
}

task<void> consulting_hour(exec::executor& ex) {
  sync::mutex line(ex);
  co_await exec::with_scope([&](exec::open_scope& callers) {
    callers.start(call(ex, line, "Ada", 10_min));
    callers.start(call(ex, line, "Grace", 2_min));
    callers.start(call(ex, line, "Linus", 10_min));
  });
}
```

<!-- output: examples/sync_phone.out -->
```text
 0 min: Ada talks to the doctor
 2 min: Grace hangs up
 5 min: Linus talks to the doctor
```

The one who hung up took nothing, and the next in the queue is not held up.

| | It says no with | When |
|---|---|---|
| `take`, `lock` | a turn or a guard that is `false` | called off, or the semaphore or mutex was destroyed before the task went on |
| `wait` | `io::error::canceled` | called off |
| `send` | `io::error::canceled`, `io::error::closed` | called off, or the channel was closed first. The value is still yours, if it has a name |
| `receive` | an empty `optional` | called off, or closed and empty. `token.requested()` tells which |
| `try_receive` | an empty `optional` | it would have to wait |
| `try_send` | `send_outcome::full`, `send_outcome::closed` | it would have to wait, or never can. The value is still yours |

None of them throws. A loop that repeats `try_send` ends on `closed`, which does not
change any more. A token that was called off before you came does not stop a `take` or a
`lock` that need not wait: you get your place, and it goes back as always.

A semaphore can also be counted by hand: `co_await site.acquire()`, `site.try_acquire()`
and `site.release()`, for a place that one task takes and another gives back. Then each
way out has to release, an exception too, and an `acquire` with a token has to be asked
whether it got its place: one that was called off has nothing to release, and GCC does not
warn when you drop its answer.

- **Two tasks wait for each other.** Nothing reports it while the rest of the program goes
  on, or while a socket is waited for. Take two mutexes in the same order everywhere.
- **It is destroyed while someone waits.** The program ends with
  `vtr panic: assertion failed: list_.empty()`, and for a mutex that somebody holds with
  `a sync::mutex was destroyed while it was locked`. Once the waiting tasks were let go,
  by `set()`, `release()` or `close()`, you may destroy it, even if they have not run yet.
  But a turn gives its place back to the semaphore, which has to be there still, and
  nothing notices when it is not. So let the scope that holds the tasks end first, as in
  all the programs here.
- **It is used from another thread or an interrupt handler.** Nothing notices, and the
  queues break. Use a ring for the one, and for the other `exec::interrupt_source`, the
  executor's way from a handler to a task.

## Testing your program

With a simulated clock a test can try a thousand mornings in which everybody comes at
another time. The seed decides the times, so a morning that fails, fails again:

<!-- example: examples/sync_printer_test.cpp#test -->
```cpp
using way_to_print = decltype(print)&; // with the lock or without

task<void> people_come(exec::executor& ex, sim::world& world, printer& office, way_to_print print,
                       exec::open_scope& people) {
  const auto a_while = [&] { return time::milliseconds(1 + int(world.random().below(20))); };
  for (const char* document : {"aaaa", "bbb", "cc"}) {
    co_await ex.sleep_for(a_while());
    people.start(print(ex, office, document, a_while()));
  }
}

// Whether each document came out in one piece, in the order they came.
task<bool> morning(exec::executor& ex, sim::world& world, way_to_print print) {
  printer office{sync::mutex(ex), {}};
  co_await exec::with_scope(
      [&](auto& people) { return people_come(ex, world, office, print, people); });
  co_return office.paper == "aaaabbbcc";
}

int right(way_to_print print) {
  int mornings = 0;
  for (std::uint64_t seed = 1; seed <= 1000; ++seed) {
    sim::world world(seed);
    mornings += exec::run(world, [&](auto& ex) { return morning(ex, world, print); });
  }
  return mornings;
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
which tasks wait for each other ends with
`nothing can happen any more in the simulated world`. The world cannot say which tasks
those are: look for the guard or turn that is held too long.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The tools for one thread are complete enough that vtr's own disk, card and web code uses
them. The rings carry the messages between cores in its multicore examples, and a thread
that takes from one sleeps and wakes in one call. A task awaits what a thread sends with
`sync::mailbox`, and a call on another thread with `sync::workers`.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "a task awaits nothing from another core" breaks 4: in an image each core has a loop of
  its own, and a message between them is polled for. Wanted: a mailbox between two cores.
- Held by the release check: `tests/rings_test.cpp`.
