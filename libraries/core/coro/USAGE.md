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
50. In between, `main` had control. A `vtr::task` does nothing until something starts it:
`co_await` does, `vtr::when_all` starts all it is given and waits for them, and
`start_detached` starts one that nobody waits for. Link `vtr::coro` and, on Linux,
`vtr_allocators_hosted_pages` (on Windows `vtr_allocators_windows_pages`): the memory for
coroutines comes from there.

`question` is the part to adapt to your own callbacks:

- `await_suspend` gets the waiting coroutine as something to call, and calling it goes on
  after the `co_await`. Call it once, later and not from inside `await_suspend`, and from
  the thread that runs your loop.
- If the callback brings the answer, store it first:
  `[this, waiting](int a) { answer = a; waiting(); }`. The `question` stays where it is
  until the `co_await` is over.
- If the answer is there already, from a cache say, return `true` from `await_ready`. Then
  nothing waits, and `await_resume` is called at once.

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

vtr::task<void> buffer_scoped(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  const int days = co_await question{loop, 10, 2};
  int first = 0;
  {
    char text[4096]; // gone before the next wait
    std::snprintf(text, sizeof text, "%d days", days);
    first = text[0];
  }
  co_await question{loop, 10, first};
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

[`coro_cost.cpp`](examples/coro_cost.cpp) starts each with
`start_detached(one_question(std::allocator_arg, frames, loop))` and prints
`frames.largest` and the allocations of the default pool. With GCC 14 in this repository's
debug build:

<!-- output: examples/coro_cost.gcc.out -->
```text
one_question      112 bytes, 2 allocations
product_page      216 bytes, 6 allocations
buffer_inside    4224 bytes, 2 allocations
buffer_scoped    4232 bytes, 2 allocations
buffer_outside    136 bytes, 2 allocations
```

Clang 20 in its optimized one:

<!-- output: examples/coro_cost.clang.out -->
```text
one_question       80 bytes, 2 allocations
product_page      264 bytes, 4 allocations
buffer_inside    4176 bytes, 2 allocations
buffer_scoped      80 bytes, 2 allocations
buffer_outside     80 bytes, 2 allocations
```

- **How large is a frame?** Here a hundred bytes or two, and what you declare in it. The
  4 KiB buffer went into the frame, which holds it for as long as the coroutine runs. A
  scope around the buffer helps with an optimizing Clang and not with GCC. In a plain
  function that the coroutine calls, the buffer is on the stack and gone again, with
  either. Clang without optimization makes frames several times larger, so measure the
  build you ship.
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

On a small machine, or to keep one customer's order together, give the frames a place.
Any object with an `allocate` and a `deallocate` will do.
[`coro_memory.cpp`](examples/coro_memory.cpp) has one to copy, `frame_slots`: room for so
many frames of up to so many bytes. Every coroutine that is to use it takes it first:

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
never got as far as that: its own frame is made by the call `order(...)`, which throws
`vtr::out_of_space`, and `run_order` catches that.

Check your own type with `static_assert(vtr::alloc::allocator<my_frames>);`. One that
lacks a function, or whose functions are not `noexcept`, is no compile error where you
pass it: the frames then come from the default pool without a word.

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

Two more things can happen, and a program that starts coroutines should hear of both:
nobody catches the exception, or an answer never comes.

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
      } catch (...) { // nothing may leave this function
        std::puts("a page failed");
      }
    };
  }
};
```

Give the hook to `start_detached(show_page(loop), &hook)`. To be able to give the page up
as well, start it in two steps: `const auto running = vtr::make_detached(show_page(loop),
&hook)`, then `running.resume()`. [`coro_errors.cpp`](examples/coro_errors.cpp) does that
with three pages, and calls `running.destroy()` where the loop has nothing left and the
page has not finished:

<!-- output: examples/coro_errors.out -->
```text
20 ms: no price now (connection refused), but 4 in stock
show_page: over
a page failed: connection refused
careless_page: over
forgotten_page: still waiting, given up
```

- **Nobody catches it.** `on_failure` gets it, and then `on_done` is called as after a
  success, so note the failure if you must tell the two apart. Without an `on_failure` the
  program ends with `exception escaped the detached task` and, if you gave
  `start_detached` a name as its third argument, that name. An exception that leaves
  `on_failure` itself ends the program too, hence the `catch (...)`.
- **The answer never comes.** The coroutine waits for ever and keeps its frame.
  `destroy()` gives it up and frees the frames of the coroutines it was waiting for. Make
  sure first that no callback will still call it, and do it only while `on_done` has not
  come. One that waits in a `when_all`, as `show_page` does, cannot be given up: the
  program ends with a panic. So see that each question gets an answer, a failure at the
  latest. `vtr::executor` has time limits, but they end only what listens to its cancel
  token. Its sleeps do, and a `question` of your own does not until you write that.

The hook has to outlive the coroutine. When the machine is out of memory, calling a
coroutine throws `vtr::out_of_space`, and `make_detached` returns an empty handle.

One mistake no message will tell you about: a coroutine that takes a reference to
something that is gone when it goes on. Pass by value what its caller does not keep, and
do not give a coroutine lambda captures.

## Testing your program

The event loop of the first program is already a test's: its time is a number, a half-hour
wait takes none, and each run is the same. Let the test hand in the questions, and so
choose the answers and when they come:

<!-- example: examples/coro_page_test.cpp#page -->
```cpp
// The code under test: when the customer can have it, or 0 when nobody knows.
vtr::task<void> delivery(event_loop& loop, question price, question stock, int& days) {
  int cents = 0, pieces = 0;
  try {
    co_await vtr::when_all(ask(price, cents), ask(stock, pieces));
    days = co_await question{loop, 15, pieces > 0 ? 2 : 14};
  } catch (const vtr::connection_failure&) {
    days = 0;
  }
}

void check(const char* name, int pieces) {
  event_loop loop;
  int days = -1;
  const bool started =
      vtr::start_detached(delivery(loop, {loop, 30, 1299}, {loop, 20, pieces}, days));
  loop.run();
  std::printf("%-10s %2d days, after %d ms%s\n", name, days, loop.now, started ? "" : "?");
}
```

<!-- example: examples/coro_page_test.cpp#cases -->
```cpp
check("in stock:", 4);
check("sold out:", 0);
check("no answer:", fails);
```

<!-- output: examples/coro_page_test.out -->
```text
in stock:   2 days, after 45 ms
sold out:  14 days, after 45 ms
no answer:  0 days, after 30 ms
```

For code that must survive running out of memory,
[`coro_refusals.cpp`](examples/coro_refusals.cpp) refuses each frame of an order once.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is what every waiting function in vtr is written with, from the drivers to the HTTP
server, and errors between coroutines behave as in ordinary C++. Where coroutines meet the
rest of a program, at your callbacks, at the start and at the end, it still takes code
that a library should have.

- `int cents = 0, stock = 0;` breaks 1: `when_all` brings no results back, so each task
  writes to a variable declared before it, and `ask` exists only for that. Wanted:
  `const auto [cents, stock] = co_await vtr::when_all(price(loop), stock(loop));`.
- `bool await_ready() { return false; }` breaks 1: waiting for a callback takes a type
  with three functions, two of which say nothing. Wanted:
  `co_await vtr::callback([&](auto done) { loop.call_after(30, done); });`.
- `on_failure = [](detached_hook*, std::exception_ptr failure) noexcept {` breaks 1: to
  print why a page failed takes a struct, function pointers, a cast to one's own type and
  a rethrow. Wanted:
  `vtr::start_detached(show_page(loop), [](std::exception_ptr failure) { ... });`.
- `running.destroy(); // nobody will call it back: the loop has nothing left` breaks 2:
  the same line ends the program when the page waits in a `when_all`. Wanted: a
  `destroy()` that works wherever the coroutine waits.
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
