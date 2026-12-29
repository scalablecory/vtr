# coro: coroutines, for code that waits and reads as if it did not

A page needs a price and a stock level from two services, and then a delivery date that
depends on the stock. With callbacks, that is a counter, a struct to keep the first answer
until the second one comes, and three functions that nobody can read in order. With
`vtr::task` it is one function that says `co_await` where it waits.

This is for a program that has an event loop already, a window system's, a game's or a
library's, whose answers come as callbacks. It needs no thread, and fits the loop that you
have. If you have none, start with [`vtr::executor`](../../io/executor/USAGE.md), which
brings timers, time limits and cancellation for the same tasks.

## A first program

The page, with a small event loop standing in for yours.

<!-- example: examples/coro_example.cpp -->
```cpp
// A shop's product page. It asks for the price and the stock at the same time, and then for
// the delivery time, which depends on the stock.
#include <cstdio>
#include <functional>
#include <map>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/start.hpp>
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

// A question to a service, which calls back with the answer.
vtr::task<int> ask(event_loop& loop, int milliseconds, int answer) {
  co_return co_await vtr::callback<int>(
      [&](auto done) { loop.call_after(milliseconds, [done, answer] { done(answer); }); });
}

vtr::task<void> show_page(event_loop& loop) {
  const auto [cents, pieces] = co_await vtr::when_all(ask(loop, 30, 1299), ask(loop, 20, 4));
  std::printf("%d ms: %d.%02d euros, %d in stock\n", loop.now, cents / 100, cents % 100, pieces);

  const int days = co_await ask(loop, 15, pieces > 0 ? 2 : 14);
  std::printf("%d ms: with you in %d days\n", loop.now, days);
}

int main() {
  event_loop loop;
  vtr::start(show_page(loop), // runs until the page first has to wait
             [](const std::exception& e) { std::printf("no page: %s\n", e.what()); });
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
`co_await` does, `vtr::when_all` starts all it is given, waits for them and gives what
each returned, and `vtr::start` starts one that nobody waits for. Its second argument
hears of what the page throws. Link `vtr::coro`.

`ask` is the part to adapt to your own callbacks. `vtr::callback<int>` calls what you give
it with a `done`, and the coroutine goes on when somebody calls `done(answer)`:

- `done` is eight bytes, may be copied freely, and fits in a `std::function` or a lambda.
  A C library that gives you back only a `void*` needs an object of yours that it points
  to: keep the `done` in that. Leave out the `<int>` for an event without a value:
  `co_await vtr::callback([&](auto done) { ... })`.
- Only the first call counts. A second one does nothing, and neither does one that comes
  when the coroutine is no longer there.
- Call it on the thread that runs the coroutine. From another thread, or an interrupt,
  hand the answer to your loop first.
- An answer that is there already, from a cache say, may be given at once, inside the
  call.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Ask for a whole list at once

How many products a basket has is known only when the program runs. Put the tasks into a
`std::vector` and give it away; `#include <vtr/coro/when_all_range.hpp>`:

<!-- example: examples/coro_basket.cpp#basket -->
```cpp
vtr::task<void> show_basket(event_loop& loop, std::vector<int> products) {
  std::vector<vtr::task<int>> asked;
  for (const int product : products)
    asked.push_back(price(loop, product));
  const std::vector<int> cents = co_await vtr::when_all(std::move(asked));

  for (std::size_t i = 0; i < products.size(); ++i)
    std::printf("%d ms: product %d costs %d cents\n", loop.now, products[i], cents[i]);
}
```

<!-- output: examples/coro_basket.out -->
```text
30 ms: product 1 costs 100 cents
30 ms: product 3 costs 300 cents
30 ms: product 2 costs 200 cents
```

The results have the order of the tasks, whichever came first. All of the tasks start at
once: when a service should not get a thousand questions together, hand them over in
parts. If one fails, see [When it goes wrong](#when-it-goes-wrong): it is as with two.

The tasks and the results take their room from the vector's allocator. In a web handler
that can be the request's arena: `vtr::alloc::arena_std_vector<vtr::task<int>>
asked(arena);` from `<vtr/arena/arena_allocator.hpp>`.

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
  co_await ask(loop, 10, 0);
}

vtr::task<void> product_page(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  const auto [cents, pieces] = co_await vtr::when_all(price(loop), stock(loop));
  co_await ask(loop, 15, pieces > 0 ? 2 : 14);
}

vtr::task<void> buffer_inside(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  char text[4096];
  std::snprintf(text, sizeof text, "%d days", co_await ask(loop, 10, 2));
  co_await ask(loop, 10, text[0]);
}

vtr::task<void> buffer_scoped(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  const int days = co_await ask(loop, 10, 2);
  int first = 0;
  {
    char text[4096]; // gone before the next wait
    std::snprintf(text, sizeof text, "%d days", days);
    first = text[0];
  }
  co_await ask(loop, 10, first);
}

int first_letter(int days) {
  char text[4096];
  std::snprintf(text, sizeof text, "%d days", days);
  return text[0];
}
vtr::task<void> buffer_outside(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  const int days = co_await ask(loop, 10, 2);
  co_await ask(loop, 10, first_letter(days));
}
```

[`coro_cost.cpp`](examples/coro_cost.cpp) starts each with
`vtr::start(one_question(std::allocator_arg, frames, loop))` and prints `frames.largest`
and the allocations of the default pool. Both builds below have `VTR_ASYNC_FRAMES` on, as
a Linux build has by default, so that a trace names the tasks that wait: it adds 16 to 80
bytes to each of these frames. With GCC 14 in this repository's debug build:

<!-- output: examples/coro_cost.gcc.out -->
```text
one_question      200 bytes, 2 allocations
product_page      312 bytes, 6 allocations
buffer_inside    4376 bytes, 2 allocations
buffer_scoped    4384 bytes, 2 allocations
buffer_outside    288 bytes, 2 allocations
```

Clang 20 in its optimized one:

<!-- output: examples/coro_cost.clang.out -->
```text
one_question      192 bytes, 2 allocations
product_page      600 bytes, 4 allocations
buffer_inside    4304 bytes, 2 allocations
buffer_scoped     208 bytes, 2 allocations
buffer_outside    208 bytes, 2 allocations
```

- **How large is a frame?** Here some hundred bytes, and what you declare in it. The 4 KiB
  buffer went into the frame, which holds it for as long as the coroutine runs. A scope
  around the buffer helps with an optimizing Clang and not with GCC. In a plain function
  that the coroutine calls, the buffer is on the stack and gone again, with either. Clang
  without optimization makes frames several times larger, so measure the build you ship.
- **How many are there?** The page takes six: its own, those of `price` and `stock`, one
  more for each task given to `when_all`, and one for `vtr::start`. Clang puts those of
  `price` and `stock` inside the page's own, which is why it needs four and why that one
  is larger.
- **What does a callback cost?** No allocation: `one_question` waits for one and takes
  two, its own frame and the start's. The wait lies in the frame. `done` is a number in a
  table that has room for 32 waits at once on each thread; with more, the table grows from
  the default pool. (The example's event loop allocates for its `std::multimap`, which is
  not counted.)
- **Where do the frames come from?** From `vtr::alloc::default_pool`, a pool for each
  thread that reuses freed blocks and asks the system for more in large chunks. Beside the
  frames, a task allocates nothing unless something throws.

The bytes are what the allocator is asked for. They include 16 that say where to free the
frame; one from the default pool takes 8 for that.

## Keep the frames in memory of your own

On a small machine, or to keep one customer's order together, give the frames a place.
`vtr::fixed_frames<3, 512>` has room for three of up to 512 bytes each. Make the
coroutines members of a class, and name the place there, once for all of them:

<!-- example: examples/coro_memory.cpp#order -->
```cpp
template <class Frames>
struct shop {
  event_loop& loop;
  Frames frames = {};
  Frames& coroutine_frame_allocator() noexcept { return frames; } // for all of them below

  vtr::task<int> price(int cents) { co_return co_await ask(loop, 10, cents); }

  vtr::task<void> order() {
    int total = 0;
    for (const int cents : {1299, 450, 2000})
      total += co_await price(cents);
    std::printf("%d ms: %d.%02d euros\n", loop.now, total / 100, total % 100);
  }
};

void run_order(auto& shop) {
  const auto off = [](const std::exception& e) { std::printf("the order is off: %s\n", e.what()); };
  try {
    vtr::start(shop, shop.order(), off);
  } catch (const vtr::out_of_space& e) { // no room for the order itself
    off(e);
  }
  shop.loop.run();
}
```

<!-- example: examples/coro_memory.cpp#main -->
```cpp
shop<vtr::fixed_frames<3, 512>> roomy{loop}; // the start, the order, and the price it waits for
run_order(roomy);

shop<vtr::fixed_frames<3, 32>> cramped{loop};
run_order(cramped);
```

<!-- output: examples/coro_memory.out -->
```text
30 ms: 37.49 euros
the order is off: no space
every frame fits in 512 bytes: yes
allocations outside: 0
```

Three slots are enough for three prices, since the frame of one price is gone before the
next is asked for. A coroutine of vtr looks for `coroutine_frame_allocator` in its class;
the first argument of `start` says that its own frame goes there, too. A coroutine outside
the class, called by one inside, takes the default pool. To give it the same place, let it
take `std::allocator_arg_t` and the frames as its first two parameters:
`tax(std::allocator_arg, frames, cents)`. The slots have to outlive the frames in them; if
they do not, the program ends there.

The cramped order found no room for its own frame. That throws `vtr::out_of_space` from
the call `shop.order()`, and a refusal of the start's frame throws the same, so one
`catch` hears of both. A price that finds no room throws inside the order, which goes to
the handler. To choose the number of bytes, run the program with large slots and print
`frames.largest()`.

Any object with an `allocate` and a `deallocate` that are `noexcept` will do in place of
`fixed_frames`. A type that lacks something is a compile error that says what. So is a
`vtr::alloc::arena`, which frees nothing before all of it.

## When it goes wrong

A coroutine throws, and the one that waits for it catches, as if it were a call. A
callback has nobody to throw to, so it gives `done` the bad news, and the `co_await`
throws it:

<!-- example: examples/event_loop.hpp#failing -->
```cpp
// No coroutine, so it has no frame: write `co_await ask(...)`.
inline auto ask(event_loop& loop, int milliseconds, int answer) {
  return vtr::callback<int>([&](auto done) {
    loop.call_after(milliseconds, [done, answer] {
      if (answer == fails)
        done.fail(vtr::connection_failure(vtr::errc::connection_refused));
      else
        done(answer);
    });
  });
}
```

`done.fail` takes one of the kinds in `<vtr/core/failure.hpp>`, or for an exception of
your own a `std::exception_ptr`: `done.fail(std::make_exception_ptr(my_error()))`. `done`
itself throws nothing: an answer that cannot be made, such as a `std::string` without
memory, is thrown from the `co_await` too.

<!-- example: examples/coro_errors.cpp#catch -->
```cpp
vtr::task<void> show_page(event_loop& loop) {
  try {
    const auto [cents, pieces] = co_await vtr::when_all(price(loop), stock(loop));
    std::printf("%d ms: %d cents, %d in stock\n", loop.now, cents, pieces);
  } catch (const vtr::connection_failure& e) {
    std::printf("%d ms: nothing to show now: %s\n", loop.now, e.what());
  }
}
```

With `when_all` the exception comes when all are done, here at 20 ms although the price
failed at 10. If several fail you get the one that failed first, and the others are
dropped. A failure stops none of them, and what they returned is gone with it. To show the
stock without a price, catch in `price` and let it return a `std::optional<int>`. **Beside
a task that runs until it is told to stop, the exception never comes**: there use
`exec::when_all` of the `executor` library, which tells the others to stop. To wait for
something more after a failure, do it below the `catch`, since C++ allows no `co_await`
inside one.

**Nobody catches it.** Then the handler given to `vtr::start` gets it:

<!-- example: examples/coro_errors.cpp#careless -->
```cpp
vtr::start(careless_page(loop), report);
loop.run();
```

`report` takes a `const std::exception&`; a handler may take a `std::exception_ptr`
instead. Without a handler the program ends, and says which type of exception it was. So
it does when the handler itself throws, and when a handler that wants a `std::exception`
would have to take something else, such as a thrown `int`.

**The answer never comes.** The coroutine waits for ever and keeps its frame. To be able
to give it up, keep its task in a variable, start it there, and empty that. What the
callback's function returned then runs, which is the place to tell the source that nobody
listens any more:

<!-- example: examples/coro_errors.cpp#forgotten -->
```cpp
// Asks a service that never calls back.
vtr::task<void> forgotten_page() {
  co_await vtr::callback(
      [](auto /*done*/) { return []() noexcept { std::puts("the question is taken back"); }; });
  std::puts("an answer after all");
}
```

<!-- example: examples/coro_errors.cpp#give-up -->
```cpp
vtr::task<void> page = forgotten_page();
page.handle().resume(); // runs until it first has to wait
loop.run();             // the loop has nothing left, and the page has not finished
page = {};
```

[`coro_errors.cpp`](examples/coro_errors.cpp) runs the three pages:

<!-- output: examples/coro_errors.out -->
```text
20 ms: nothing to show now: connection refused
a page failed: connection refused
the question is taken back
```

The frames of the coroutines it was waiting for go too, those in a `when_all` included. A
`done` that is called later is harmless, but memory of the coroutine that you lent to the
source is not: take it back in that returned function. A coroutine in the middle of
reading or writing one of vtr's streams must not be given up: that ends the program, which
says so. Better still, see that each question gets an answer, a failure at the latest.
With `vtr::executor` a time limit does it: `vtr::exec::callback` is the same call, and
listens to a cancel token.

A task that you keep in a variable goes with the await: after `co_await std::move(order);`
its frame and its parameters are gone, and `order` is empty. A lease or a lock that you
passed to it is given back there, not at the end of the block.

One mistake no message will tell you about: a coroutine that takes a reference to
something that is gone when it goes on. Pass by value what its caller does not keep, and
do not give a coroutine lambda captures.

## When the customer goes on to the next page

A page that is no longer wanted should not print its price. Let an object own the task
that shows the pages: a new task put in its place gives the old one up, and so does the
end of the object. Which page comes after which, the pages say themselves, by what they
return, and one loop runs them all:

<!-- example: examples/coro_give_up.cpp#page -->
```cpp
class shop_window {
public:
  explicit shop_window(event_loop& loop) : loop_(&loop) {}
  shop_window(const shop_window&) = delete; // the task uses this object where it is
  shop_window& operator=(const shop_window&) = delete;

  // The customer's click. The page that was there goes, loaded or not.
  void open(int product) {
    showing_ = browse(product);
    showing_.handle().resume(); // runs until it first has to wait
  }

private:
  // Shows one page after the other, until one stays.
  vtr::task<void> browse(std::optional<int> product) {
    while (product) {
      bool failed = false;
      try {
        product = co_await show(*product);
      } catch (const std::exception& e) {
        std::printf("%d ms: no product %d: %s\n", loop_->now, *product, e.what());
        failed = true;
      }
      if (failed) {
        co_await vtr::callback([this](auto done) { loop_->call_after(1000, done); });
        product = 1; // the home page
      }
    }
  }

  // Returns the product to show next, if there is one.
  vtr::task<std::optional<int>> show(int product) {
    const auto [cents, pieces] =
        co_await vtr::when_all(price(*loop_, product), stock(*loop_, product));
    if (pieces == 0)
      co_return product + 1; // its successor
    std::printf("%d ms: product %d: %d cents, %d in stock\n", loop_->now, product, cents, pieces);
    co_return std::nullopt;
  }

  event_loop* loop_;
  vtr::task<void> showing_; // the last member, so the first to go: the task uses the others
};
```

A lamp that gets another order while it fades is the same program, without the loop:

<!-- example: examples/coro_give_up.cpp#lamp -->
```cpp
class lamp {
public:
  explicit lamp(event_loop& loop) : loop_(&loop) {}
  lamp(const lamp&) = delete;
  lamp& operator=(const lamp&) = delete;

  void fade_to(int level) {
    fading_ = fade(level);
    fading_.handle().resume();
  }

private:
  vtr::task<void> fade(int level) {
    while (level_ != level) {
      level_ += level_ < level ? 1 : -1;
      std::printf("%d ms: level %d\n", loop_->now, level_);
      co_await vtr::callback([this](auto done) { loop_->call_after(5, done); });
    }
  }

  event_loop* loop_;
  int level_ = 0;
  vtr::task<void> fading_;
};
```

<!-- example: examples/coro_give_up.cpp#use -->
```cpp
shop_window window(loop);
window.open(7);
window.open(2); // 7 is given up
loop.run();
window.open(4); // sold out, and sends the customer on to 5
loop.run();
window.open(3); // fails, and after a while the home page is there
loop.run();

lamp bedside(loop);
bedside.fade_to(3);
loop.call_after(7, [&] { bedside.fade_to(0); });
loop.run();
```

[`coro_give_up.cpp`](examples/coro_give_up.cpp) prints:

<!-- output: examples/coro_give_up.out -->
```text
20 ms: product 2: 200 cents, 2 in stock
60 ms: product 5: 500 cents, 5 in stock
80 ms: no product 3: connection refused
1100 ms: product 1: 100 cents, 1 in stock
1100 ms: level 1
1105 ms: level 2
1107 ms: level 1
1112 ms: level 0
```

- **May a page open the next one itself?** It returns it. `open` is for your event loop, a
  click or a timer. Called from inside a page, it would destroy the coroutine that is
  running, and so would deleting the window there.
- **Who hears of a failure?** The one `catch` in `browse`, and the one pause after it
  keeps a shop without a network from asking again at once. Catch everything there: the
  task keeps what leaves it, and nobody looks.
- **Why can the window not be copied or moved?** Its task goes on with the window that it
  was started in, and would use it after its end. For the same reason the task is the last
  member: it goes first, while what its locals may still use is there.
- **What else must stay out of its way?** Do not write `co_await std::move(showing_)`:
  that takes the task out of the window, which then gives up nothing when it goes.

## Testing your program

The event loop of the first program is already a test's: its time is a number, a half-hour
wait takes none, and each run is the same. Let the test say what the services answer and
when:

<!-- example: examples/coro_page_test.cpp#page -->
```cpp
struct service {
  int milliseconds, answer; // when it answers, and what
};
vtr::task<int> answer_of(event_loop& loop, service one) {
  co_return co_await ask(loop, one.milliseconds, one.answer);
}

// The code under test: when the customer can have it, or 0 when nobody knows.
vtr::task<void> delivery(event_loop& loop, service price, service stock, int& days) {
  try {
    const auto [cents, pieces] =
        co_await vtr::when_all(answer_of(loop, price), answer_of(loop, stock));
    days = co_await ask(loop, 15, pieces > 0 ? 2 : 14);
  } catch (const vtr::connection_failure&) {
    days = 0;
  }
}

void check(const char* name, int pieces) {
  event_loop loop;
  int days = -1;
  vtr::start(delivery(loop, {30, 1299}, {20, pieces}, days));
  loop.run();
  std::printf("%-10s %2d days, after %d ms\n", name, days, loop.now);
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
server, and errors between coroutines behave as in ordinary C++. Your callbacks, the start
and the memory each take one call.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `page.handle().resume();` breaks 1: it starts a task that stays in its variable, and
  says so with a raw handle. Written a second time it would go on with a coroutine that
  waits for something. Wanted: a call that only starts, `page.start();`.
