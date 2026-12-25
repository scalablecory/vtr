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

#include <cstdio>
#include <vtr/time/system_clock.hpp>
#include <vtr/time/text.hpp>

using namespace vtr;

int main() {
  time::system_clock clock;
  const time::instant start = clock.now();
  const egg_timer egg(time::clock_ref(clock), 30_ms);

  while (!egg.ready())
    clock.sleep_until(clock.now() + egg.left());

  const time::duration took = clock.now() - start;
  std::printf("the egg is ready after %s\n", time::text(took).c_str());
}
```

<!-- output: examples/time_example.out -->
```text
the egg is ready after ...s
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

There are two types, and mixing them up does not compile. A `duration` is a length. Write
one as you say it, `30_ms`, `4_min`, with `_ns`, `_us`, `_ms`, `_s`, `_min` or `_h`, after
`using namespace vtr` or `using namespace vtr::literals`. A number that is in a variable
goes through a function, from `nanoseconds(n)` to `hours(n)`. An `instant` is a moment on
one clock. An instant plus a duration is an instant, and the difference of two instants
is a duration. Both are a whole number of nanoseconds, which you find in `.ns`; a duration
also has `count_ms()` and `count_us()`.

To print one, make a `text` of it, as here: `2.500 ms`, `30.071 ms`, and from a minute on
`26 min 30 s`. It allocates nothing, and lives as long as the statement it is made in, so
give it a name to keep it. `c_str()` is for `printf`, `view()` a `std::string_view`. What
does not fit is cut, never rounded up.

All of them take whole numbers. `0.5_s`, `seconds(0.5)` and `1_s * 0.5` do not compile:
write `500_ms`, or `1_s / 2`. The number comes second: `1_s * 3`, not `3 * 1_s`.

A clock is any type with `instant now() noexcept`, and `clock_ref` lets one function take
them all. `system_clock`, for Linux and Windows, is in `<vtr/time/system_clock.hpp>`. It
is what the standard library calls its `steady_clock`, not its `system_clock`. Its
`sleep_until` stops the whole thread. If you wait for more than one thing at a time, let
[`vtr::executor`](../../io/executor/USAGE.md) do it.

`text` is in `<vtr/time/text.hpp>`, and the rest in `<vtr/time/time.hpp>`. Link
`vtr::time`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Keep many timers in one list

A stove full of pots, and you want to know when the next is done. The list is in
`<vtr/time/timer_queue.hpp>`:

<!-- example: examples/time_kitchen.cpp#pots -->
```cpp
struct pot : time::timer_node { // the place in the list is part of the pot
  const char* what;
  pot(const char* name, time::instant done) : what(name) { when = done; }
};

int main() {
  const time::instant noon{};
  pot rice("rice", noon + 12_min);
  pot eggs("eggs", noon + 4_min);
  pot soup("soup", noon + 25_min);

  time::timer_queue<pot> stove;
  stove.insert(rice);
  stove.insert(eggs);
  stove.insert(soup);

  stove.erase(rice);                  // somebody took it off early
  stove.move(soup, soup.when + 90_s); // the soup needs longer

  while (const pot* next = stove.first()) {
    const time::instant now = next->when; // here a real kitchen sleeps until then
    while (const pot* done = stove.pop_expired(now))
      std::printf("after %s: %s\n", time::text(now - noon).c_str(), done->what);
  }
}
```

<!-- output: examples/time_kitchen.out -->
```text
after 4 min: eggs
after 26 min 30 s: soup
```

A `timer_node` brings one member, `when`, the moment it is due.

`first()` shows the pot that is done first and leaves it in, and is `nullptr` when the
stove is empty. `pop_expired(now)` takes out one pot whose time is `now` or earlier, or
gives `nullptr`. If you only want to know until when you can sleep, ask `next()`, which
for an empty list says `instant::max()`, never. A pot knows whether it is in the list,
`soup.armed()`, and one that is out can go in again.

The list takes no memory, since the links lie in the pots. So adding one cannot fail, and
there may be any number. It also means that a pot must stay where it is, so it can be
neither copied nor moved, and a `std::vector` that would have to grow does not compile.
Keep the pots in a `std::list`, or in a vector of `std::unique_ptr`, and take each off the
stove before you erase it.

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

A timer that repeats is moved to a new time when it is due. Which one, matters when the
program was held up meanwhile:

<!-- example: examples/time_blink.cpp#turn -->
```cpp
struct lamp : time::timer_node {
  time::duration every = 1_s; // more than zero
};

// Sets the lamp to its first turn after `now`, and leaves out those that are over.
void next_turn(time::timer_queue<lamp>& due, lamp& light, time::instant now) {
  const std::int64_t over = (now - light.when).ns / light.every.ns;
  due.move(light, light.when + light.every * (over + 1));
}
```

<!-- example: examples/time_blink.cpp#use -->
```cpp
const time::instant start{};
time::timer_queue<lamp> due;
lamp porch;
porch.when = start + 1_s;
due.insert(porch);

for (const time::duration at : {1000_ms, 2000_ms, 7300_ms, 8000_ms}) { // when it looks
  const time::instant now = start + at;
  while (due.next() <= now) {
    lamp& light = *due.first();
    next_turn(due, light, now);
    std::printf("%s: blink, and again at %s\n", time::text(at).c_str(),
                time::text(light.when - start).c_str());
  }
}
due.erase(porch);
```

<!-- output: examples/time_blink.out -->
```text
1.000 s: blink, and again at 2.000 s
2.000 s: blink, and again at 3.000 s
7.300 s: blink, and again at 8.000 s
8.000 s: blink, and again at 9.000 s
```

The turns that were missed are left out, and the lamp stays in step. Moved by `every`
alone it would make up for each of them: one that blinks every 10 ms, held up for an hour,
would blink 360,001 times at once. And the new time must be later than `now`: moved to
`now` itself, the lamp is due again, and the loop never ends.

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
  std::printf("%s\n", time::text(clock.now() - start).c_str());

  // The other way: at which count has a millisecond, 1,000,000 ns, certainly passed?
  std::printf("after %llu counts\n",
              static_cast<unsigned long long>(clock.scale.deadline_tick(1'000'000)));
}
```

<!-- output: examples/time_board.out -->
```text
2.499 ms
after 54001 counts
```

The scale is exact or a little too small, never too large, so 2.5 ms read as 2,499,999
ns, and the text cuts that to 2.499. At 54 MHz the clock loses less than half a
millisecond in a year by it. `deadline_tick`, which takes nanoseconds, allows for this: an
alarm set to its count does not ring before the clock says that the time has come (a test
tries it from 24 MHz to 5.2 GHz, for more than a year of running). It may be one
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
std::printf("an hour later it still is: %s\n", never + 1_h == never ? "yes" : "no");

std::printf("1.9 ms in whole ms: %lld\n", static_cast<long long>((1900_us).count_ms()));
```

<!-- output: examples/time_never.out -->
```text
never is the last instant: yes
an hour later it still is: yes
1.9 ms in whole ms: 1
```

The ends are 292 years away. What you do with `.ns` yourself is an ordinary integer, and
does overflow.

- **A pot is destroyed while it is in the list.** The list then points to nothing. Nothing
  reports it but AddressSanitizer, and what happens next is anybody's guess. Take it out
  first: `if (rice.armed()) stove.erase(rice);`.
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
  reports it. Use `move`.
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
  const egg_timer egg(time::clock_ref(clock), 4_min);

  clock.at += 4_min - 1_ns;
  const bool too_early = egg.ready();
  clock.at += 1_ns;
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
these lists. Lengths read as they are said, and print the same way.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const std::int64_t over = (now - light.when).ns / light.every.ns;` breaks 2: a timer
  that repeats needs a calculation, and the obvious one makes up for every missed turn.
  Wanted: `due.repeat(light, light.every, now)`, which leaves them out.
- `const egg_timer egg(time::clock_ref(clock), 30_ms);` breaks 1: the clock is wrapped by
  hand. Wanted: `const egg_timer egg(clock, 30_ms);`.
