# coro: write code that waits as if it did not

A page needs a price and a stock level from two services, and then a delivery date that
depends on the stock. With callbacks, that is a counter, a struct to keep the first answer
until the second one comes, and three functions that nobody can read in order. With
`vtr::task` it is one function that says `co_await` where it waits. It needs no thread and
no particular event loop: it works with the one you have. If you have none, start with
`vtr::executor`, which brings timers, time limits and cancellation for the same tasks.

## A first program

The page, with a small event loop standing in for yours.

<!-- example: examples/coro_example.cpp -->
```cpp
// A shop's product page. It needs the price and the stock, which are asked for at the same
// time, and then the delivery time, which depends on the stock.
#include <cstdio>
#include <functional>
#include <map>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>

// Stands in for your event loop: calls each callback when its time has come.
struct event_loop {
  int now = 0; // milliseconds
  std::multimap<int, std::function<void()>> due;

  void call_after(int milliseconds, std::function<void()> callback) {
    due.emplace(now + milliseconds, std::move(callback));
  }
  void run() {
    while (!due.empty()) {
      const auto next = due.extract(due.begin());
      now = next.key();
      next.mapped()();
    }
  }
};

// A question to a service, made to work with co_await. The service calls back after some
// milliseconds, and the callback is the waiting coroutine itself.
struct question {
  event_loop& loop;
  int milliseconds, answer;

  bool await_ready() { return false; } // the answer is not there yet, so wait
  void await_suspend(std::coroutine_handle<> waiting) { loop.call_after(milliseconds, waiting); }
  int await_resume() { return answer; } // what co_await gives
};

vtr::task<void> ask(question service, int& answer) { answer = co_await service; }

vtr::task<void> show_page(event_loop& loop) {
  int cents = 0, stock = 0;
  co_await vtr::when_all(ask({loop, 30, 1299}, cents), ask({loop, 20, 4}, stock));
  std::printf("%d ms: %d.%02d euros, %d in stock\n", loop.now, cents / 100, cents % 100, stock);

  const int days = co_await question{loop, 15, stock > 0 ? 2 : 14};
  std::printf("%d ms: with you in %d days\n", loop.now, days);
}

int main() {
  event_loop loop;
  if (!vtr::start_detached(show_page(loop))) // runs until the page first has to wait
    return 1;
  std::printf("%d ms: the page waits, the program goes on\n", loop.now);
  loop.run();
}
```

<!-- output: examples/coro_example.out -->
```text
0 ms: the page waits, the program goes on
30 ms: 12.99 euros, 4 in stock
45 ms: with you in 2 days
```

Both questions were on their way at once: the page had its two answers after 30 ms, not
50. In between, `main` had control. `vtr::when_all` waits for everything it is given, and
`start_detached` starts a coroutine that nobody waits for. Until one or the other, a
`vtr::task` does nothing: `show_page(loop)` alone only prepares the page, and dropping it
is harmless. Link `vtr::coro` and, on Linux, `vtr_allocators_hosted_pages` (on Windows
`vtr_allocators_windows_pages`): the memory for coroutines comes from there.

`question` is the part to adapt to your own callbacks. `await_suspend` gets the waiting
coroutine as something to call, and calling it goes on after the `co_await`. Call it once,
later and not from inside `await_suspend`, and from the thread that runs your loop: a
callback that arrives on another thread first hands over to the loop. A callback that
brings the answer with it stores it first:
`[this, waiting](int a) { answer = a; waiting(); }`. The `question` stays where it is
until the `co_await` is over.

## Know what it allocates

A call of a coroutine makes a frame, one block of memory with its parameters and local
variables, which lasts until the call's `vtr::task` is gone. To measure one, let it take
its frame from `counting_frames`, an allocator for tests from
`<vtr/coro/testing/counting_frames.hpp>`: a coroutine whose first two parameters are
`std::allocator_arg_t` and a reference to an allocator uses that one.

<!-- example: examples/coro_cost.cpp#coroutines -->
```cpp
// A leading std::allocator_arg and an allocator say where a coroutine's frame comes from.
vtr::task<void> one_question(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  co_await question{loop, 10, 0};
}

vtr::task<void> product_page(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  int cents = 0, stock = 0;
  co_await vtr::when_all(ask({loop, 30, 1299}, cents), ask({loop, 20, 4}, stock));
  co_await question{loop, 15, stock > 0 ? 2 : 14};
}

vtr::task<void> buffer_inside(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  char text[4096];
  std::snprintf(text, sizeof text, "%d days", co_await question{loop, 10, 2});
  co_await question{loop, 10, text[0]};
}

int first_letter(int days) {
  char text[4096];
  std::snprintf(text, sizeof text, "%d days", days);
  return text[0];
}
vtr::task<void> buffer_outside(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  const int days = co_await question{loop, 10, 2};
  co_await question{loop, 10, first_letter(days)};
}
```

<!-- example: examples/coro_cost.cpp#measure -->
```cpp
// Runs a coroutine to its end and prints what it took.
void measure(const char* name, auto coroutine) {
  event_loop loop;
  counting_frames frames; // passes each request on to the default pool
  const auto before = vtr::alloc::default_pool::stats().allocations;
  const bool started = vtr::start_detached(coroutine(std::allocator_arg, frames, loop));
  loop.run();
  const auto taken = vtr::alloc::default_pool::stats().allocations - before;
  std::printf("%-15s %5zu bytes, %llu allocations%s\n", name, frames.largest,
              static_cast<unsigned long long>(taken), started ? "" : " (not started)");
}
```

GCC 14 in this repository's debug build:

<!-- output: examples/coro_cost.gcc.out -->
```text
one_question      112 bytes, 2 allocations
product_page      216 bytes, 6 allocations
buffer_inside    4224 bytes, 2 allocations
buffer_outside    136 bytes, 2 allocations
```

Clang 20 in its optimized one:

<!-- output: examples/coro_cost.clang.out -->
```text
one_question       80 bytes, 2 allocations
product_page      264 bytes, 4 allocations
buffer_inside    4176 bytes, 2 allocations
buffer_outside     80 bytes, 2 allocations
```

- **How large is a frame?** Here a hundred bytes or two, and what you declare in it. The
  4 KiB buffer went into the frame, which holds it for as long as the coroutine runs. In a
  plain function that the coroutine calls, the buffer is on the stack and gone again.
- **How many are there?** The page takes six: its own, one for each `ask`, one more for
  each task given to `when_all`, and one for `start_detached`. Clang puts the two `ask`
  frames inside the page's own, which is why it needs four and why that one is larger.
- **Where do they come from?** From `vtr::alloc::default_pool`, a pool for each thread
  that reuses freed blocks and asks the system for more in large chunks. Beside the
  frames, a task allocates nothing unless something throws. (The example's event loop
  does, with its `std::multimap`, and is not counted.)

The bytes are what the allocator is asked for. They include 16 that say where to free the
frame; one from the default pool takes 8 for that.

## Keep the frames in memory of your own

On a small machine, or to put a bound on one customer's order, give the frames a place.
Any object with these two functions will do. The unnamed number is the alignment; what is
aligned to 64, as here, is right for every frame:

<!-- example: examples/coro_memory.cpp#slots -->
```cpp
// Room for so many frames at once, each of up to `Bytes` bytes.
template <std::size_t Slots, std::size_t Bytes>
class frame_slots {
public:
  void* allocate(std::size_t bytes, std::size_t) noexcept {
    for (slot& one : slots_)
      if (!one.taken && bytes <= Bytes) {
        one.taken = true;
        return one.room;
      }
    return nullptr;
  }
  void deallocate(void* frame, std::size_t, std::size_t) noexcept {
    for (slot& one : slots_)
      if (one.room == frame)
        one.taken = false;
  }

private:
  struct slot {
    alignas(64) std::byte room[Bytes];
    bool taken = false;
  };
  slot slots_[Slots];
};
static_assert(vtr::alloc::allocator<frame_slots<2, 512>>);
```

Keep the `static_assert`. An argument that lacks one of the two functions, or takes other
arguments, is no compile error: the frames then come from the default pool without a word.

<!-- example: examples/coro_memory.cpp#order -->
```cpp
vtr::task<int> price(std::allocator_arg_t, auto&, event_loop& loop, int cents) {
  co_return co_await question{loop, 10, cents};
}

vtr::task<void> order(std::allocator_arg_t, auto& frames, event_loop& loop) {
  int total = 0;
  try {
    for (const int cents : {1299, 450, 2000})
      total += co_await price(std::allocator_arg, frames, loop, cents);
    std::printf("%d ms: %d.%02d euros\n", loop.now, total / 100, total % 100);
  } catch (const vtr::out_of_space& e) { // no room for the frame of a price
    std::printf("the order is off: %s\n", e.what());
  }
}

void run_order(auto& frames) {
  event_loop loop;
  try {
    if (!vtr::start_detached(order(std::allocator_arg, frames, loop)))
      std::puts("the default pool has no memory");
    loop.run();
  } catch (const vtr::out_of_space& e) { // no room for the frame of the order itself
    std::printf("no order: %s\n", e.what());
  }
}
```

<!-- example: examples/coro_memory.cpp#main -->
```cpp
frame_slots<2, 512> enough; // one for the order, one for the price that it waits for
run_order(enough);

frame_slots<2, 64> cramped;
run_order(cramped);
```

<!-- output: examples/coro_memory.out -->
```text
30 ms: 37.49 euros
no order: no space
allocations outside the slots: 1
```

Two slots are enough for three prices, since the frame of one price is gone before the
next is asked for. `order` passes `frames` on to what it calls: a coroutine called without
it takes the default pool. The slots have to outlive the frames in them. The one
allocation outside them is the small frame of `start_detached` itself. The cramped order
never got as far as that: its own frame is made, or refused, by the call `order(...)`.

Measure how large the slots must be, with the compiler and the options you ship: an
optimizing Clang puts frames inside their caller's here too, which takes fewer slots and
larger ones.

## When it goes wrong

A coroutine throws, and the one that waits for it catches, as if it were a call. A
callback has nobody to throw to, so a `question` keeps the bad news and throws where the
waiting coroutine goes on:

<!-- example: examples/event_loop.hpp#failing -->
```cpp
int await_resume() {
  if (answer == fails)
    vtr::raise<vtr::connection_failure>(vtr::errc::connection_refused);
  return answer;
}
```

`vtr::raise` throws one of the kinds in `<vtr/core/failure.hpp>`; an exception of your own
does as well.

<!-- example: examples/coro_errors.cpp#catch -->
```cpp
vtr::task<void> show_page(event_loop& loop) {
  int cents = 0, stock = 0;
  try {
    co_await vtr::when_all(ask({loop, 10, fails}, cents), ask({loop, 20, 4}, stock));
    std::printf("%d ms: %d cents, %d in stock\n", loop.now, cents, stock);
  } catch (const vtr::connection_failure& e) {
    std::printf("%d ms: no price now (%s), but %d in stock\n", loop.now, e.what(), stock);
  }
}
```

With `when_all` the exception comes when all are done, here at 20 ms although the price
failed at 10. If several fail you get the one that failed first, and the others are
dropped. What the other tasks wrote is there: a failure stops none of them. To wait for
something more after a failure, do it below the `catch`, since C++ allows no `co_await`
inside one.

Three more things can happen, and a program that starts coroutines should hear of each:
nobody catches the exception, an answer never comes, or there is no memory to start.

<!-- example: examples/coro_errors.cpp#hook -->
```cpp
struct page_hook : vtr::detached_hook {
  bool finished = false;
  page_hook() {
    on_done = [](detached_hook* self) noexcept { static_cast<page_hook*>(self)->finished = true; };
    on_failure = [](detached_hook*, std::exception_ptr failure) noexcept {
      try {
        std::rethrow_exception(std::move(failure));
      } catch (const std::exception& e) {
        std::printf("a page failed: %s\n", e.what());
      }
    };
  }
};
```

<!-- example: examples/coro_errors.cpp#run -->
```cpp
void run(const char* name, event_loop& loop, vtr::task<void> page) {
  page_hook hook;
  const std::coroutine_handle<> running = vtr::make_detached(std::move(page), &hook);
  if (!running) {
    std::printf("%s: no memory to start it\n", name);
    return;
  }
  running.resume(); // to its first wait; start_detached does these two in one
  loop.run();
  std::printf("%s: %s\n", name, hook.finished ? "over" : "still waiting, given up");
  if (!hook.finished)
    running.destroy(); // nobody will call it back: the loop has nothing left
}
```

<!-- output: examples/coro_errors.out -->
```text
20 ms: no price now (connection refused), but 4 in stock
show_page: over
a page failed: connection refused
careless_page: over
forgotten_page: still waiting, given up
```

- **Nobody catches it.** `on_failure` gets it, and then `on_done` is called as after a
  success, so note the failure if you must tell the two apart. Without an
  `on_failure` the program ends with `exception escaped the detached task` and, if you
  gave `start_detached` a name as its third argument, that name.
- **The answer never comes.** The coroutine waits for ever and keeps its frame.
  `destroy()` gives it up and frees the frames of the coroutines it was waiting for. Make
  sure first that no callback will still call it, and do it only while `on_done` has not
  come. One that waits in a `when_all`, as `show_page` does at first, cannot be given up
  this way: the program ends with a panic. So see that each of those questions gets an
  answer, a failure at the latest, or use `vtr::executor`, which has time limits.
- **There is no memory.** Calling a coroutine whose frame is refused throws
  `vtr::out_of_space`; `start_detached`, for its own small frame, returns `false`, and
  `make_detached` an empty handle.

The hook has to outlive the coroutine. Here `run` waits for it to end, or ends it.

One mistake no message will tell you about: a coroutine that takes a reference to
something that is gone when it goes on. Pass by value what its caller does not keep, and
do not give a coroutine lambda captures.

## Testing your program

The event loop of the first program is already a test's: its time is a number, a half-hour
wait takes none, and each run is the same. What is hard to bring about is running out of
memory in the middle. `counting_frames` refuses the frame you choose, so refuse each of
them once:

<!-- example: examples/coro_refusals.cpp#refuse -->
```cpp
// Runs an order with frame number `nth` refused. Whether there was such a frame.
bool refuse(std::size_t nth, int& unheard, int& left) {
  event_loop loop;
  vtr::testing::counting_frames frames{.refuse_after = nth, .refusals = 1};
  int total = 0;
  try {
    vtr::start_detached(order(std::allocator_arg, frames, loop, total));
    loop.run();
  } catch (const vtr::out_of_space&) {
    total = -1; // the order's own frame
  }
  unheard += frames.refused != 0 && total != -1;
  left += frames.in_use() != 0;
  return frames.refused != 0;
}
```

<!-- output: examples/coro_refusals.out -->
```text
every frame refused once: yes
refusals not heard of: 0
runs that left a frame behind: 0
```

`refuse` is called with 0, 1, 2 and so on, until an order has no such frame. This `order`
is the one from above, with a total of -1 in its `catch`. `in_use()` is also the check for
a leak: 0 once everything is over.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is what every waiting function in vtr is written with, from the drivers to the HTTP
server, and errors behave as in ordinary C++. Bringing your own callbacks and your own
memory still takes code that a library should have.

- `int cents = 0, stock = 0;` breaks 1: `when_all` brings no results back, so each task
  writes to a variable declared before it, and `ask` exists only for that. Wanted:
  `const auto [cents, stock] = co_await vtr::when_all(price(loop), stock(loop));`.
- `bool await_ready() { return false; }` breaks 1: waiting for a callback takes a type
  with three functions, two of which say nothing. Wanted:
  `co_await vtr::callback([&](auto done) { loop.call_after(30, done); });`.
- `} catch (const vtr::out_of_space& e) { // no room for the frame of the order itself`
  breaks 2: a start that finds no memory throws or returns `false`, depending on which of
  two frames was refused, so a careful caller checks both. Wanted: one of the two.
- `if (!vtr::start_detached(order(std::allocator_arg, frames, loop)))` breaks 3: the
  start's own frame, and `when_all`'s, come from the default pool whatever allocator you
  name. Wanted: `vtr::start_detached(std::allocator_arg, frames, std::move(task))`.
- `class frame_slots {` breaks 4: there is no ready-made place of a fixed size for frames.
  Wanted: `vtr::fixed_frames<2, 512> frames;`.
- `static_assert(vtr::alloc::allocator<frame_slots<2, 512>>);` breaks 5: without this
  line, an object that is no allocator is accepted and not used. Wanted: a compile error.
- "links the page source besides `vtr::coro`" breaks 1: without that second target the
  linker asks for `take_system_chunks`, which names neither the target nor the reason.
  Wanted: `vtr::coro` brings it.
