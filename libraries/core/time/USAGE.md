# time: how long, until when, and what is due next

A timeout, a stopwatch, a list of a thousand things that must each happen at its own
moment. `vtr::time` has the numbers for these, and the list. It works the same in a Linux
program and on a chip without an operating system, and code written with it can be tested
without waiting: in a test, you move the clock by hand.

This is time for measuring, not the date. A clock here only goes forward, from a start
that means nothing, and is never put right. For days and time zones look elsewhere.

## A first program

An egg timer, with the clock of the system:

<!-- example: examples/time_example.cpp -->
```cpp
// Waits for a very small egg, with the clock of the system.
#include "egg_timer.hpp"

#include <chrono>
#include <cstdio>
#include <thread>

using namespace vtr;

// The standard library's clock, as a clock for vtr.
struct system_clock {
  time::instant now() noexcept {
    const auto since = std::chrono::steady_clock::now().time_since_epoch();
    return {std::chrono::duration_cast<std::chrono::nanoseconds>(since).count()};
  }
};

int main() {
  system_clock clock;
  const time::instant start = clock.now();
  const egg_timer egg(time::clock_ref(clock), time::milliseconds(30));

  while (!egg.ready())
    std::this_thread::sleep_for(std::chrono::nanoseconds(egg.left().ns));

  const time::duration took = clock.now() - start;
  std::printf("the egg is ready, and not too early: %s\n",
              took >= time::milliseconds(30) ? "yes" : "no");
}
```

<!-- output: examples/time_example.out -->
```text
the egg is ready, and not too early: yes
```

The timer itself takes any clock, so a test can bring its own:

<!-- example: examples/egg_timer.hpp#timer -->
```cpp
class egg_timer {
public:
  egg_timer(vtr::time::clock_ref clock, vtr::time::duration how_long)
      : clock_(clock), ready_(clock.now() + how_long) {}

  [[nodiscard]] bool ready() const { return clock_.now() >= ready_; }
  [[nodiscard]] vtr::time::duration left() const { return ready_ - clock_.now(); }

private:
  vtr::time::clock_ref clock_;
  vtr::time::instant ready_;
};
```

There are two types, and mixing them up does not compile. A `duration` is a length, made
with `seconds`, `milliseconds`, `microseconds` or `nanoseconds`. An `instant` is a moment
on one clock. An instant plus a duration is an instant, and the difference of two instants
is a duration. Both are a whole number of nanoseconds, which you find in `.ns`; a duration
also has `count_ms()` and `count_us()`. To print seconds with their milliseconds, print
`count_ms() / 1000` and `count_ms() % 1000`.

**All of them take whole numbers, and cut a fraction off.** `seconds(0.5)` is no time at
all, and so is `seconds(1) * 0.5`. GCC says nothing about it unless you compile with
`-Wconversion`. Write `milliseconds(500)`, or `seconds(1) / 2`.

A clock is any type with `instant now() noexcept`, and `clock_ref` lets one function take
them all. If your code uses vtr's Linux I/O, there is one ready, `uring::monotonic_clock`,
and an executor has its own `now()`. In a program that has nothing else from vtr,
`std::chrono` does the same.

All of this is in `<vtr/time/time.hpp>`. Link `vtr::time`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Keep many timers in one list

A stove full of pots, and you want to know when the next is done. The list is in
`<vtr/time/timer_heap.hpp>`:

<!-- example: examples/time_kitchen.cpp#pots -->
```cpp
struct pot : time::timer_node { // the place in the list is part of the pot
  const char* what;
  pot(const char* name, time::instant done) : what(name) { when = done; }
};

int main() {
  const time::instant noon{};
  pot rice("rice", noon + time::seconds(12 * 60));
  pot eggs("eggs", noon + time::seconds(4 * 60));
  pot soup("soup", noon + time::seconds(25 * 60));

  time::timer_heap stove;
  stove.insert(rice);
  stove.insert(eggs);
  stove.insert(soup);

  stove.erase(rice); // somebody took it off early

  stove.erase(soup); // the soup needs longer: out, change it, and in again
  soup.when += time::seconds(5 * 60);
  stove.insert(soup);

  while (!stove.empty()) {
    const time::instant now = stove.next(); // here a real kitchen sleeps until then
    while (time::timer_node* done = stove.pop_expired(now))
      std::printf("%2d min: %s\n", static_cast<int>((now - noon).ns / 60'000'000'000),
                  static_cast<pot*>(done)->what);
  }
}
```

<!-- output: examples/time_kitchen.out -->
```text
 4 min: eggs
30 min: soup
```

`next()` says until when you can sleep; for an empty list it says `instant::max()`, never.
So do not put a pot in that is never done: the list then looks empty to whoever sleeps,
and this loop takes the pot out at once. `pop_expired(now)` takes out one pot whose time
is `now` or earlier, or gives `nullptr`. A pot knows whether it is in the list,
`soup.armed()`, and one that is out can go in again. Which pot is next, the list does not
tell without taking it out.

The list takes no memory, since the links lie in the pots. So adding one cannot fail, and
there may be any number. It also means that **a pot must stay where it is while it is in
the list**. A `std::vector` moves its elements when it grows or when one is erased, and a
`std::deque` when one is erased from its middle. Keep the pots in a `std::list`, or in a
vector of `std::unique_ptr`, and take each off the stove before you erase it.

Adding one and asking for the next take the same short time for ten or a million. Taking
one out is quick on average, but now and then one pays for many: after a million inserts,
some took a few milliseconds here. A timing wheel is the other well-known way. Where most
timers are called off early, as timeouts are, calling one off and setting it anew took
this on the [README's](README.md#benchmarks) old laptop:

| Timers in the list | this list | a timing wheel |
|---|---|---|
| 16 | 44 ns | 54 ns |
| 1,024 | 67 ns | 51 ns |
| 65,536 | 103 ns | 63 ns |

### Do something again and again

A timer that repeats goes back into the list with a new time. Which one, matters when the
program was held up meanwhile:

<!-- example: examples/time_blink.cpp#turn -->
```cpp
struct lamp : time::timer_node {
  time::duration every = time::seconds(1); // more than zero
};

// Sets the lamp to its first turn after `now`, and leaves out those that are over.
void next_turn(lamp& light, time::instant now) {
  const std::int64_t over = (now - light.when).ns / light.every.ns;
  light.when += light.every * (over + 1);
}
```

<!-- example: examples/time_blink.cpp#use -->
```cpp
time::timer_heap due;
lamp porch;
porch.when = time::instant{} + time::seconds(1);
due.insert(porch);

for (const int at : {1000, 2000, 7300, 8000}) { // when the program looks, in ms
  const time::instant now = time::instant{} + time::milliseconds(at);
  while (time::timer_node* node = due.pop_expired(now)) {
    auto& light = static_cast<lamp&>(*node);
    next_turn(light, now);
    due.insert(light);
    std::printf("%d ms: blink, and again at %d ms\n", at,
                static_cast<int>(light.when.since_epoch().count_ms()));
  }
}
due.erase(porch);
```

<!-- output: examples/time_blink.out -->
```text
1000 ms: blink, and again at 2000 ms
2000 ms: blink, and again at 3000 ms
7300 ms: blink, and again at 8000 ms
8000 ms: blink, and again at 9000 ms
```

The turns that were missed are left out, and the lamp stays in step. With `when += every`
alone it would make up for each of them: one that blinks every 10 ms, held up for an hour,
would blink 360,001 times at once. And the new time must be later than `now`: with
`when = now`, `pop_expired(now)` gives you the same timer again, and the loop never ends.

If you write tasks, you do not need this list: `co_await ex.sleep_for(...)` of
[`vtr::executor`](../../io/executor/README.md) uses it for you.

## Read a chip's counter

A chip has no nanoseconds, only a counter that runs at some speed. `tick_scale`, from
`<vtr/time/tick_scale.hpp>`, converts without a division each time:

<!-- example: examples/time_board.cpp#board -->
```cpp
std::uint64_t counter = 0; // on a board, a register

struct board_clock {
  time::tick_scale scale = time::tick_scale::from_hz(54'000'000);
  time::instant now() noexcept { return {static_cast<std::int64_t>(scale.to_ns(counter))}; }
};

int main() {
  board_clock clock;
  const time::instant start = clock.now();
  counter += 135'000;
  std::printf("%lld us\n", static_cast<long long>((clock.now() - start).count_us()));

  // The other way: at which count has a millisecond, 1,000,000 ns, certainly passed?
  std::printf("after %llu counts\n",
              static_cast<unsigned long long>(clock.scale.deadline_tick(1'000'000)));
}
```

<!-- output: examples/time_board.out -->
```text
2499 us
after 54001 counts
```

The scale is a little too small and never too large, so exactly 2.5 ms read as 2,499,999
ns, and `count_us()` cuts that to 2499. At 54 MHz the clock loses less than half a
millisecond in a year by it. `deadline_tick`, which takes nanoseconds, allows for this: an
alarm set to its count does not ring before the clock says that the time has come (tried
at random times in the first ten years of running, from 1 Hz to 5 GHz). It may be one
count later than it had to be, and a few on a fast counter: three at 2.8 GHz.

## When it goes wrong

No call here fails. Only do not divide a duration by 0: as with any integer, that is
undefined, and on a PC it ends the program. Adding, subtracting and multiplying do not
overflow: they stop at the ends of time. That gives you a useful word, never:

<!-- example: examples/time_never.cpp#never -->
```cpp
const time::instant now{5'000'000'000};
const time::instant never = now + time::duration::max();
std::printf("never is the last instant: %s\n", never == time::instant::max() ? "yes" : "no");
std::printf("an hour later it still is: %s\n",
            never + time::seconds(3600) == never ? "yes" : "no");

std::printf("1.9 ms in whole ms: %lld\n",
            static_cast<long long>(time::microseconds(1900).count_ms()));
```

<!-- output: examples/time_never.out -->
```text
never is the last instant: yes
an hour later it still is: yes
1.9 ms in whole ms: 1
```

The ends are 292 years away. What you do with `.ns` yourself is an ordinary integer, and
does overflow.

- **A pot is destroyed or moved while it is in the list.** The list then points to
  nothing. Nothing reports it but AddressSanitizer, and what happens next is anybody's
  guess. Take it out first: `if (rice.armed()) stove.erase(rice);`. A copy of a pot in the
  list believes that it is in the list too: do not copy one.
- **A pot is put in twice, or taken out when it is not in.** The program ends with
  `vtr panic: assertion failed`. If you take it out of a list that it is not in while it
  is in another, often nothing reports it, and both lists are then wrong.
- **The list is destroyed before its pots.** They still say `armed()`, and cannot be put
  into another. Empty the list first.
- **Two pots are done at the same moment.** They come out in any order, not as you put
  them in.
- **Two threads use one list.** Nothing in it is locked. The same goes for an interrupt
  handler.
- **`when` is changed while the pot is in the list.** The order is then wrong, and nothing
  reports it. Take it out, change it, and put it back.
- **Whole milliseconds are cut, not rounded.** `count_ms()` of 1.9 ms is 1.
- **Two instants from different clocks** can be subtracted, and the answer means nothing.
- **The clock is gone.** A `clock_ref` only points to it, so the clock must live longer.
- **The computer slept.** Linux's steady clock stands still meanwhile, and so do your
  timers.
- **The counter starts again.** Many chips count only 32 bits, which at 54 MHz are over
  in 80 seconds. `to_ns` wants a count that goes on: add the rounds yourself.

## Testing your program

Give your code a clock that you set by hand, and four minutes are over at once:

<!-- example: examples/time_egg_test.cpp#test -->
```cpp
struct hand_clock {
  time::instant at;
  time::instant now() noexcept { return at; }
};

int main() {
  hand_clock clock;
  const egg_timer egg(time::clock_ref(clock), time::seconds(4 * 60));

  clock.at += time::seconds(4 * 60) - time::nanoseconds(1);
  const bool too_early = egg.ready();
  clock.at += time::nanoseconds(1);
  std::printf("a moment before: %s, at four minutes: %s\n", too_early ? "ready" : "not ready",
              egg.ready() ? "ready" : "not ready");
}
```

<!-- output: examples/time_egg_test.out -->
```text
a moment before: not ready, at four minutes: ready
```

Test the moment before too, as here: a timer that is always ready passes the other half.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Every timeout in vtr is one of these durations, and every sleeping task lies in one of
these lists. What is missing are the comforts that `std::chrono` has.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `pot rice("rice", noon + time::seconds(12 * 60));` breaks 1: there is nothing longer
  than a second. Wanted: `noon + 12_min`.
- `static_cast<long long>((clock.now() - start).count_us()));` breaks 1: a duration cannot
  be printed. Wanted: `time::text(took)`, which says `2.500 ms`, as `vtr::log` does.
- `static_cast<pot*>(done)->what);` breaks 3: the list forgets what it holds, and a wrong
  cast is not noticed. Wanted: `time::timer_heap<pot>`, which also shows its first pot.
- `const auto since = std::chrono::steady_clock::now().time_since_epoch();` breaks 4: each
  program on a system writes this clock itself. Wanted: `time::system_clock`.
