# timebase: from GPS time or a counter to the date and time, 23:59:60 included

A GPS satellite does not know what day it is. It says "week 2424, second 345600", and it
is 18 seconds ahead of your watch. The timer in your microcontroller says 3,184,021,113,
and starts again at zero every 18 seconds. A log wants 2026-06-24 23:59:42.

This library converts between them with integers: a moment is a number of seconds and a
fraction in steps of 2^-64 second, much finer than a counter's tick, and what has to be
rounded is rounded there. It needs no operating system and allocates nothing, and it can
run while the program compiles. If you have an operating system and only want leap
seconds, the standard `std::chrono::utc_clock` has them too.

## A first program

<!-- example: examples/timebase_first.cpp -->
```cpp
// Turns the time of a GPS receiver, a week and a second, into a date and a time of day.
#include <cstdint>
#include <cstdio>
#include <vtr/timebase/text.hpp>
#include <vtr/timebase/timescale.hpp>

namespace timebase = vtr::timebase;

int main() {
  const auto leaps = timebase::leap_table::builtin();

  for (std::uint64_t second = 15; second <= 19; ++second) {
    const auto moment = timebase::from_gnss(timebase::gps, {1930, second, 0});
    const auto utc = leaps.to_utc(moment);
    if (!utc) {
      std::puts(describe(utc.error()));
      return 1;
    }
    std::printf("GPS week 1930, second %d is %s\n", int(second), timebase::format(*utc).c_str());
  }
}
```

<!-- output: examples/timebase_first.out -->
```text
GPS week 1930, second 15 is 2016-12-31 23:59:58
GPS week 1930, second 16 is 2016-12-31 23:59:59
GPS week 1930, second 17 is 2016-12-31 23:59:60
GPS week 1930, second 18 is 2017-01-01 00:00:00
GPS week 1930, second 19 is 2017-01-01 00:00:01
```

New Year of 2017 came a second late, and the clock showed 23:59:60. A program that counts
86,400 seconds in each day is off by one from there on.

`moment` counts every second there is (the scale is called TAI). UTC, the time of the
clocks on the wall, stops for a leap second now and then, so subtract two moments and
never two dates. For the Galileo or the BeiDou satellites write `timebase::galileo` or
`timebase::beidou` in place of `timebase::gps`. Link `vtr::timebase`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Show it on the wall

`format` writes a moment, `civil` takes it apart into year, month, day, hour, minute and
second:

<!-- example: examples/timebase_wall.cpp#wall -->
```cpp
std::puts(timebase::format(*utc).c_str());
std::puts(timebase::format(*utc, {.digits = 3, .minutes_east = 60}).c_str()); // Berlin, winter

const auto berlin = timebase::civil(*utc, 60);
std::printf("it is %02u:%02u on %u.%u.\n", berlin.hour, berlin.minute, berlin.day, berlin.month);

// A timer of 48 MHz read zero at that moment, and 1,000,001 when something happened.
const timebase::counter_map timer(0, moment, timebase::period_from_hz(48'000'000));
std::puts(timebase::format(*leaps.to_utc(timer.apply(1'000'001)), {.digits = 9}).c_str());
```

<!-- output: examples/timebase_wall.out -->
```text
2026-12-24 12:03:02
2026-12-24 13:03:02.000+01:00
it is 13:03 on 24.12.
2026-12-24 12:03:02.020833354
```

You say how far your place is from UTC: when summer time begins is decided by parliaments,
and this library does not follow them. If you have an operating system, `std::chrono` does.
Digits are cut off, as on the display of a clock, so a text never shows a second that has
not begun.

A program that deals with clocks also has lengths of time, errors and rates, and a sign or
a power of ten is soon wrong. `vtr/timebase/units.hpp` has them as types:
`timebase::ns(2.1)` is a time, `timebase::ahead(timebase::ms(40))` a clock's error, and
`timebase::slow(timebase::per_million(20))` its rate. You read them the same way:
`error.behind().ms()` is -40 here, and there is no way to get the number without the word.

## Make a clock of a timer

A timer of 32 bits at 240 MHz is back at zero after 18 seconds, and its crystal is not
quite at 240 MHz. Two objects from `vtr/timebase/clock_map.hpp` make it a clock that goes
on for as long as you keep reading the timer:

<!-- example: examples/timebase_counter.cpp#counter -->
```cpp
timebase::counter_extender<32> timer; // counts on where the 32 bits start again
const auto start = timebase::instant::from_seconds(0);
timebase::counter_map clock(timer.update(timer_after(0)), start,
                            timebase::period_from_hz(240'000'000));

for (int second = 5; second <= 3600; second += 5) // more often than every 8.9 s
  timer.update(timer_after(second * 1000));
show("after an hour:", clock.apply(timer.value()));

// It is 3 ppm fast. From here on a count is a little shorter; nothing jumps.
clock.set_period(timer.value(), timebase::period_from_hz(240'000'720));
show("the same moment:", clock.apply(timer.value()));
show("half a second later:", clock.apply(timer.extend(timer_after(3600'500))));

// When does the timer show 3602 s sharp?
const auto at = clock.inverse(timebase::instant::from_seconds(3602));
std::printf("set the alarm to       %u\n", static_cast<std::uint32_t>(at.count));
```

<!-- output: examples/timebase_counter.out -->
```text
after an hour:         3600.010800000 s
the same moment:       3600.010800000 s
half a second later:   3600.510800000 s
set the alarm to       1191574936
```

`counter_extender` takes a timer of 2 to 63 bits. `update` has to see it more often than
once in half a round, here 8.9 seconds, and with 24 bits at 48 MHz 0.17 seconds; an
interrupt or a periodic task does that. `extend` places a reading that some hardware took
a moment ago, up to half a round before or after the last `update`, and changes nothing.
The time between two readings is `(clock.apply(b) - clock.apply(a)).seconds_double()`.

The crystal was 3 ppm fast, 10.8 ms in this hour: that you see by comparing with a better
clock, a time server for example. `set_period` corrects the rate, and the clock goes on
from where it was; the 10.8 ms are still in it. That is the next task.

## Take back 300 ms without a second that comes twice

Set a clock back, and a file is older than the one it was made from. Let it run a little
slow instead:

<!-- example: examples/timebase_slew.cpp#slew -->
```cpp
const auto now = timebase::instant::from_seconds(1'700'000'000);
const auto too_much = timebase::duration::nanoseconds(300'000'000);
const timebase::slew right(now, -too_much, timebase::ppb(500'000)); // 0.5 ms a second

for (int minute = 0; minute <= 12; minute += 3) {
  const auto shown = now + timebase::duration::seconds(minute * 60);
  std::printf("%2d min: %+.3f s\n", minute, (right.apply(shown) - shown).seconds_double());
}
std::printf("done after %.0f s\n", (right.end() - now).seconds_double());
```

<!-- output: examples/timebase_slew.out -->
```text
 0 min: +0.000 s
 3 min: -0.090 s
 6 min: -0.180 s
 9 min: -0.270 s
12 min: -0.300 s
done after 600 s
```

`apply` gives the corrected time for any moment, and later moments get later times. When
the offset is not known but measured again and again, `vtr::servo` decides how fast to go.

## When it goes wrong

**The clock made of a timer went back.** Nobody read the timer for more than half a round.
From two readings alone, 10 seconds on and 8 seconds back look the same, and
`counter_extender` takes the shorter way. Nothing reports it. If the program can be busy
for so long, let an interrupt call `update`, or use a timer with more bits.

**The date is 20 years old.** Many receivers send the week with 10 bits, so it starts
again at zero after 1024 weeks. Tell `unwrap` a week that is less than 10 years from the
truth, such as the one in which the program was built:

<!-- example: examples/timebase_trouble.cpp#week -->
```cpp
// The receiver sends 10 bits of the week, so 376 comes after each 1024 weeks once more.
show("week 376:", leaps.to_utc(timebase::from_gnss(timebase::gps, {376, 0, 0})));
// The week in which the program was built is near enough to tell which one is meant.
const std::int64_t week = timebase::unwrap(376, 10, 2400);
show("week 376, near 2400:", leaps.to_utc(timebase::from_gnss(timebase::gps, {week, 0, 0})));
```

**The time is off by exactly one second.** Leap seconds are decided half a year ahead, and
the built-in table ends with the one of 2017, the last so far. The library cannot know
that it is out of date. A GPS receiver and the IERS both announce a new one; add it:

<!-- example: examples/timebase_trouble.cpp#leap -->
```cpp
// Suppose that a leap second is announced for the end of 2035.
const std::int64_t midnight = timebase::days_from_civil(2036, 1, 1) * 86400;
const auto after_it = timebase::instant::from_seconds(midnight + 38);
show("not told of it:", leaps.to_utc(after_it));
if (leaps.add(midnight, 38)) // from then on, 38 seconds between the two scales
  show("told:", leaps.to_utc(after_it));
std::printf("%-26s %s\n",
            "off by two at once:", leaps.add(midnight + 86400, 40) ? "taken" : "refused");
```

<!-- output: examples/timebase_trouble.out -->
```text
week 376:                  1987-03-21 23:59:56
week 376, near 2400:       2026-06-20 23:59:42
not told of it:            2036-01-01 00:00:01
told:                      2036-01-01 00:00:00
off by two at once:        refused
1970:                      the time is before 1972, when leap seconds began
```

`add` refuses what cannot be: a change of more than one second, a time that is not
midnight UTC, one that is not after the last. Before 1972, UTC had no whole seconds to
TAI, and `to_utc` gives an error, which `describe` puts into words.

## Testing your program

Time is a value here, so a test needs no waiting and no clock. What you know for certain
can be checked while the program compiles:

<!-- example: examples/timebase_check.cpp#check -->
```cpp
// From one New Year to the next: 2016 had 366 days, and a second more.
constexpr auto leaps = timebase::leap_table::builtin();
constexpr auto new_year(int year) {
  return *leaps.to_tai({timebase::days_from_civil(year, 1, 1) * 86400});
}
static_assert(new_year(2017) - new_year(2016) == timebase::duration::seconds(366 * 86400 + 1));

int main() {
  int right = 0, wrong = 0;
  for (std::size_t i = 1; i < leaps.size(); ++i) // there and back, two seconds to each side
    for (int second = -2; second <= 2; ++second) {
      const auto t =
          timebase::instant::from_seconds(leaps[i].posix + leaps[i].tai_minus_utc + second);
      const auto utc = leaps.to_utc(t);
      ++(utc && leaps.to_tai(*utc) == t ? right : wrong);
    }
  std::printf("%d right, %d wrong\n", right, wrong);
}
```

<!-- output: examples/timebase_check.out -->
```text
135 right, 0 wrong
```

Test your own code at these moments as well, and with a timer that starts near its end.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The arithmetic is exact, and tested against exact fractions. This project's network time
client and the clock of its web server are built on it. It writes a moment and does not
read one from a text, and it knows no time zone's rules.
