# time: how long, until when, and what is due next

A timeout, a stopwatch, a list of a thousand things that must each happen at its own
moment. `vtr::time` has the numbers for these, and the list. It works the same in a Linux
program and on a chip without an operating system, and code written with it can be tested
without waiting: in a test, you move the clock by hand.

This is time for measuring, not the date. A clock here only goes forward, from a start that
means nothing, and is never put right. For days and time zones look elsewhere.

## A first program

An egg timer takes any clock:

<!-- example: examples/egg_timer.hpp#timer -->
```cpp
```

And here it waits with the clock of the system:

<!-- example: examples/time_example.cpp -->
```cpp
```

<!-- output: examples/time_example.out -->
```text
```

There are two types, and mixing them up does not compile. A `duration` is a length, made
with `seconds`, `milliseconds`, `microseconds` or `nanoseconds`. An `instant` is a moment
on one clock. An instant plus a duration is an instant, and the difference of two instants
is a duration. Both are a whole number of nanoseconds, which you find in `.ns`.

A clock is any type with `instant now() noexcept`, and `clock_ref` lets one function take
them all. If your code uses vtr's Linux I/O, there is one ready, `uring::monotonic_clock`,
and an executor has its own `now()`. In a program that has nothing else from vtr,
`std::chrono` does the same.

Link `vtr::time`.

## Keep many timers in one list

A stove full of pots, and you want to know which is done next:

<!-- example: examples/time_kitchen.cpp#pots -->
```cpp
```

<!-- output: examples/time_kitchen.out -->
```text
```

`next()` says until when you can sleep; for an empty list it says `instant::max()`, never.
`pop_expired(now)` takes out one pot that is due, or gives `nullptr`.

The list takes no memory, since the links lie in the pots. So adding one cannot fail, and
there is no most. Adding one and asking for the next take the same short time for ten or a
million; taking one out grows slowly with their number. With 65,536 timers of which most
are called off early, as timeouts are, a step took 103 ns on the
[README's](README.md#benchmarks) old laptop. A timing wheel, the other well-known way, took
63 there, and 54 against 44 with 16 timers.

If you write tasks, you do not need this list: `co_await ex.sleep_for(...)` of
[`vtr::executor`](../../io/executor/README.md) uses it for you.

## Read a chip's counter

A chip has no nanoseconds, only a counter that runs at some speed. `tick_scale` converts,
without a division each time:

<!-- example: examples/time_board.cpp#board -->
```cpp
```

<!-- output: examples/time_board.out -->
```text
```

`to_ns` rounds down, so 2.5 ms read as 2499 µs. `deadline_tick` makes up for it: an alarm
set to its count never rings before the clock says that the time has come.

## When it goes wrong

Nothing here fails, and at the ends of time nothing overflows. That gives you a useful
word, never:

<!-- example: examples/time_never.cpp#never -->
```cpp
```

<!-- output: examples/time_never.out -->
```text
```

The ends are 292 years away.

- **A pot is destroyed while it is in the list.** The list then points to nothing. Nothing
  reports it, and what happens next is anybody's guess. Take it out first:
  `if (rice.armed()) stove.erase(rice);`.
- **A pot is put in twice, or taken out when it is not in.** The program ends with
  `vtr panic: assertion failed`.
- **`when` is changed while the pot is in the list.** The order is then wrong, and nothing
  reports it. Take it out, change it, and put it back.
- **Whole milliseconds are cut, not rounded.** `count_ms()` of 1.9 ms is 1.
- **Two instants from different clocks** can be subtracted, and the answer means nothing.

## Testing your program

Give your code a clock that you set by hand, and four minutes are over at once:

<!-- example: examples/time_egg_test.cpp#test -->
```cpp
```

<!-- output: examples/time_egg_test.out -->
```text
```

Test the moment before too, as here: a timer that is always ready passes the other half.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Every timeout in vtr is one of these durations, and every sleeping task lies in one of these
lists. What is missing are the comforts that `std::chrono` has.

- `pot rice("rice", noon + time::seconds(12 * 60));` breaks 1: there is nothing longer than
  a second. Wanted: `noon + 12_min`.
- `static_cast<long long>((clock.now() - start).count_us()));` breaks 1: a duration cannot
  be printed. Wanted: `time::text(took)`, which says `2.500 ms`, as `vtr::log` does.
- `static_cast<pot*>(done)->what);` breaks 3: the list forgets what it holds, and a wrong
  cast is not noticed. Wanted: `time::timer_heap<pot>`.
- `const auto since = std::chrono::steady_clock::now().time_since_epoch();` breaks 4: each
  program on a system writes this clock itself. Wanted: `time::system_clock`.
