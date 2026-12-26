# estimation: what you cannot measure, from what you can

The gauge of the oil tank is good to ten litres, and you want to know when it will be
empty. The network tells your computer the time with an error of some milliseconds, a
different one each time, and then it goes down for an hour. The house has one electricity
meter and twelve things that are plugged in. In each case the number that you want is in
the readings, spread over many of them.

This library takes the readings one at a time and keeps the best answer so far. The filter
and the line also tell how far off that answer may be, which is the half of it that people
usually leave out.

![A clock's error found from scattered readings; the orange band, right 19 times in 20,
widens while the network is down, and closes again](examples/estimation_network.svg)

## A first program

<!-- example: examples/estimation_first.cpp -->
```cpp
// Says when a tank will be empty, and how sure that is, from what its gauge showed each hour.
// For a gauge that is off by about 10 litres: estimation_first 10 < litres.txt
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vtr/estimation/regression.hpp>

namespace estimation = vtr::estimation;

// The whole word as a number, or one that is none.
double number(const std::string& word) {
  char* end = nullptr;
  const double value = std::strtod(word.c_str(), &end);
  return *end == '\0' && std::isfinite(value) ? value : std::nan("");
}

int main(int argc, char** argv) {
  const double gauge = argc == 2 ? number(argv[1]) : 0;
  if (!(gauge > 0))
    return std::puts("usage: estimation_first 10 < READINGS, for a gauge off by about 10"), 1;

  estimation::weighted_line level;
  int hour = 0;
  for (std::string word; std::cin >> word; ++hour) {
    const double reading = number(word);
    if (std::isnan(reading))
      return std::printf("reading %d is no number\n", hour + 1), 1;
    level.add(hour, reading, 1 / (gauge * gauge));
  }
  if (hour < 3)
    return std::puts("too few readings"), 1;

  // How far the readings lie from the line: about 1 for each beyond the first two, if the gauge
  // is as good as you say.
  const double beyond = hour - 2;
  if (level.residual_ss() > beyond + 5 * std::sqrt(2 * beyond))
    return std::puts("this is no straight line: was it filled, or is the gauge worse?"), 1;
  if (!(level.slope() < 0))
    return std::puts("it is not getting less"), 1;

  const double empty = -level.predict(0) / level.slope();
  const double sure = 2 * std::sqrt(level.predict_variance(empty)) / std::fabs(level.slope());
  std::printf("loses %.1f litres an hour; empty at hour %.0f, give or take %.0f\n", -level.slope(),
              empty, sure);
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the answer cannot be written"), 1;
}
```

<!-- output: examples/estimation_first.out -->
```text
$ head -n 6 litres.txt | ./estimation_first 10
loses 7.2 litres an hour; empty at hour 111, give or take 72
$ ./estimation_first 10 < litres.txt
loses 8.9 litres an hour; empty at hour 90, give or take 5
$ echo 803 781 none 770 | ./estimation_first 10
reading 3 is no number
$ echo 604 598 607 631 | ./estimation_first 10
it is not getting less
$ echo 803 | ./estimation_first 10
too few readings
$ echo 800 700 600 500 800 700 600 | ./estimation_first 10
this is no straight line: was it filled, or is the gauge worse?
$ printf '803 781 770 -' | ./estimation_first 10
reading 4 is no number
$ ./estimation_first 1,5 < litres.txt
usage: estimation_first 10 < READINGS, for a gauge off by about 10
```

After six hours it hardly knows; after a day it does. While "give or take" is large beside
the hour, the tank may last much longer than the two together say, since a slower loss
moves the end further than a faster one.

What goes down on your desk may be a battery. On a laptop with Linux, its charge is in
`/sys/class/power_supply/BAT0/capacity`, in percent. Collect that once a minute, `while
sleep 60; do cat /sys/class/power_supply/BAT0/capacity; done > charge.txt`, and read
minutes and percent for the hours and litres of `./estimation_first 1 < charge.txt`.

`weighted_line` is a straight line through the readings, and no reading is stored. The
weight says how much to trust each one, so a second and better gauge can simply join in
with a weight of its own. With a weight of one over the error squared, `predict_variance`
is in real units, and twice its square root holds about 19 times in 20.

That holds when each reading is wrong by an amount of its own. A gauge that sticks, or
always reads high, is off by more than this says, and `residual_ss`, by which the program
finds out that the tank was filled in between, does not show it: with errors that last
some ten hours it held for 6 tanks in 10. And it is the error of the gauge only. Nobody
can say from this whether the tank will be used in the same way tomorrow. Link
`vtr::estimation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Follow a clock

A computer's clock gains or loses some microseconds each second, and how many changes
slowly, with the temperature for example. A straight line would hold on to yesterday. A
Kalman filter forgets as fast as the clock can change, and no faster:

<!-- example: examples/estimation_set.cpp -->
```cpp
// How far off a computer's clock is, from readings over a network that are off by 5 ms
// themselves. At minute 100 somebody sets the clock a second ahead.
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/estimation/clock_filter.hpp>

using namespace vtr;

int main() {
  estimation::clock_filter clock({.kind = estimation::plain_crystal,
                                  .offset_within = timebase::s(1),
                                  .rate_within = timebase::per_million(100)});

  clocksim::oscillator real(clocksim::quartz::plain_crystal, 1); // made up, so we know the truth
  clocksim::normal_source noise(3);
  for (int minute = 0; minute <= 180; ++minute) {
    const auto truth = real.offset() + timebase::ahead(timebase::s(minute < 100 ? 0 : 1));
    const auto reading = truth + timebase::ahead(timebase::ms(5 * noise.normal()));

    const auto became = clock.add(reading, {.jitter = timebase::ms(5)});
    if (became == estimation::reading::started_again)
      std::printf("minute %d: the clock was set\n", minute);
    if (minute % 30 == 0)
      std::printf("minute %3d: %6.1f ms ahead, within %3.1f; in truth %6.1f\n", minute,
                  clock.now().ahead().ms(), clock.within().ms(), truth.ahead().ms());

    clock.pass(timebase::s(60));
    real.step(timebase::s(60));
  }
}
```

<!-- output: examples/estimation_set.out -->
```text
minute   0:   -3.3 ms ahead, within 10.0; in truth    0.0
minute  30:    2.9 ms ahead, within 3.5; in truth    2.7
minute  60:    5.3 ms ahead, within 2.8; in truth    5.3
minute  90:    8.1 ms ahead, within 2.7; in truth    8.0
minute 107: the clock was set
minute 120: 1010.6 ms ahead, within 5.1; in truth 1010.6
minute 150: 1011.0 ms ahead, within 3.1; in truth 1013.2
minute 180: 1016.3 ms ahead, within 2.8; in truth 1015.8
```

`add` takes a reading, and `.jitter` is by how much one is typically off, here 5 ms (one
standard deviation). `pass` lets time go by, and `within()` grows with it: 19 times in 20
the truth is nearer than that. While the network is down, go on calling `pass`; an hour
later this one is still sure to 14 ms. `rate()` is how fast the clock runs, which nobody
measured: it follows from the offset, which keeps moving.

A reading that is five standard deviations from what can be is left out. When somebody
sets the clock all of them are, so the eighth in a row is believed, and `add` says
`started_again`. One that is no number is left out and tells nothing.

What it cannot see is an error that all readings share. A network that takes longer one
way than the other makes every one of them wrong by half the difference.

`plain_crystal` is the crystal of a computer or a small board. For a better clock use
`gpsdo::clock` ([gpsdo](../gpsdo/USAGE.md)), if it has a GPS receiver, or give two numbers
of your own as `.kind`: `estimation::clock_noise{.q1 = 1e-10, .q2 = 1e-15}` is what
`plain_crystal` stands for. By the first the time jitters, by 10 us in a second (its
square root, 1e-5) and by 77 us in a minute (that times the square root of 60). By the
second the rate wanders, in the same way by 0.03 ppm in a second and 0.24 ppm in a minute.
`fit_noise` finds both from the numbers that `vtr::stability` measures. Link
`vtr::timebase` too, for the units.

## Follow something else that moves

The same filter with numbers of its own, here for the picture at the top, which is again a
clock. You bring the matrices:

<!-- example: examples/estimation_network.cpp#filter -->
```cpp
estimation::ud_kalman<2> clock; // how far it is off (s), and by how much more each second
clock.init({}, vtr::linalg::matrix<2, 2>::diagonal({1, 1e-8})); // it could be 1 s, and 100 ppm

for (int minute = 0; minute <= 180; ++minute) {
  clock.predict(estimation::clock_transition2(60), estimation::clock_process_noise2(wander, 60));
  if (minute < 80 || minute >= 140) { // in between the network is down
    const double reading = computer.reading();
    clock.update({{1, 0}}, reading, 0.005 * 0.005); // off by about 5 ms; it shows no rate
    picture.reading(minute, reading);
  }
  picture.known(minute, clock.state()[0], 2 * std::sqrt(clock.variance(0)));
  picture.truth(minute, computer.off);
  computer.minute_passes();
}
```

`predict` lets time pass: the clock goes on at its rate, and the uncertainty grows.
`update` takes a reading, and it shrinks. `{1, 0}` says what a reading shows: the first
number of the two, and nothing of the second. The rate is found all the same, because the
offset keeps moving. The filter is in `vtr/estimation/kalman.hpp`, and what makes a clock
of it in `vtr/estimation/clock_model.hpp`.

A reading is off by 5 ms or so (one standard deviation), now and then by 15, and the
filter knows to within 3 (two of them). While the network is down it goes on at the rate
it found, and says that it is less and less sure, up to 14 ms after an hour. It closes in
again with the first few readings. `wander` has the two numbers of `plain_crystal`.

Three numbers instead of two, with other matrices, follow a position, a speed and an
acceleration. For something simple at a fixed interval, `abg_filter` does it without a
matrix, and without saying how sure it is.

## Take a sum apart

What does the fridge draw? There is one meter for the whole house, but you know what was
switched on:

<!-- example: examples/estimation_meter.cpp#meter -->
```cpp
// Four unknowns, all 0 at first, and no idea how large; nothing is forgotten (1.0).
estimation::rls<4> watts({}, 1e8, 1.0);

for (int minute = 1; minute <= 1000; ++minute) {
  const std::uint32_t on = random() % 8; // which of the three are on
  const double fridge = on & 1, kettle = on >> 1 & 1, lamp = on >> 2;
  watts.update({{1, fridge, kettle, lamp}}, meter(fridge, kettle, lamp));
  if (minute == 10 || minute == 100 || minute == 1000) {
    const auto& each = watts.theta();
    std::printf("%4d minutes: always on %.0f W, fridge %.0f W, kettle %.0f W, lamp %.1f W\n",
                minute, each[0], each[1], each[2], each[3]);
  }
}
```

<!-- output: examples/estimation_meter.out -->
```text
  10 minutes: always on 43 W, fridge 117 W, kettle 2002 W, lamp 10.5 W
 100 minutes: always on 46 W, fridge 119 W, kettle 2000 W, lamp 9.0 W
1000 minutes: always on 45 W, fridge 120 W, kettle 2000 W, lamp 9.4 W
```

Each minute is one equation, and `rls` keeps the values that fit all of them best. The
meter was wrong by up to 5 W, and even the lamp of 9 W is found. It works because each
thing is off sometimes, and not always together with another: what is always on together
is one thing for the meter. With less than 1.0 as the last argument it forgets, and can
follow a fridge that gets old. 0.99 is a memory of 100 readings, less than two hours here:
the lamp then came out up to 1.3 W wrong, and with 0.99999 no more than 0.2.

## When it goes wrong

**It is told a wrong size of the error.** The answer looks the same, and "give or take" is
wrong. But the filter knows how far off it expects the next reading to be, so compare:

<!-- example: examples/estimation_trouble.cpp#surprise -->
```cpp
// How surprised a filter is on average, when readings are off by 5 ms and it was told `told`.
// 1 is right.
double surprise(double told) {
  auto clock = fresh();
  double sum = 0;
  for (int minute = 0; minute < 2000; ++minute) {
    clock.predict(estimation::clock_transition2(60), estimation::clock_process_noise2(wander, 60));
    const auto seen = clock.update(offset_only, 0.005 * noise(), told * told);
    sum += seen.residual * seen.residual / seen.variance;
  }
  return sum / 2000;
}
```

<!-- output: examples/estimation_trouble.out -->
```text
told 5 ms: 1.02, told 1 ms: 24.00, told 20 ms: 0.06
944 of 1000 tanks were empty within the time given
```

(`fresh()` gives a new filter, begun like the one with matrices above, and `offset_only`
is `{{1, 0}}`.) About 1 is right. Far above, the readings are worse than it was told, as
at 24 here, or the clock changes more than `wander` says; far below, the reverse. Watch
this number in a program that runs for long; `robust::nis_monitor` does.

**It is sure of a wrong answer from the start.** `init` returns false, and leaves a filter
that is certain of 0, when a variance is 0 or negative. `{1, 0}`, for "the rate is known",
does that: a clock that was 1 s off was said to be right within 0.2 ms after the first
reading. Look at what `init` returns, and give what you know a small variance, not none.
`clock_filter` stops the program for a bound of zero.

**It believes what cannot be, or refuses what is true.** `ud_kalman::update` believes each
reading, a NaN too, which then stays for good. `preview` tells what `update` would find,
and changes nothing: leave a reading out when `residual` squared is more than 25 times
`variance`, and check `std::isfinite` first. But count what you leave out in a row, and
begin again after some: a filter without that way out was wrong for 13 hours after
somebody set the clock. `clock_filter` does all of this.

A line has no slope before it has two different places: the division gives a NaN or an
infinity, not an error.

## Testing your program

Make up tanks for which you know the answer. Do not only look whether it is close; count
how often it is within what was promised:

<!-- example: examples/estimation_trouble.cpp#count -->
```cpp
int held = 0;
for (int tank = 0; tank < 1000; ++tank) {
  estimation::weighted_line level;
  for (int hour = 0; hour < 24; ++hour)
    level.add(hour, 800 - 8.5 * hour + 10 * noise(), 1 / 100.0);
  const double empty = -level.predict(0) / level.slope();
  const double sure = 2 * std::sqrt(level.predict_variance(empty)) / std::fabs(level.slope());
  held += std::fabs(empty - 800 / 8.5) <= sure;
}
std::printf("%d of 1000 tanks were empty within the time given\n", held);
```

The last line of the output above has it: 944 of 1000, and 19 in 20 would be 950.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

For a clock it is finished: `clock_filter` is compared with an independent implementation
in 50 digits, and what it promises was counted on 2000 made-up clocks. This project's
network time client steers the clock with the filter beneath it, and its GPS-disciplined
oscillator with the one of three numbers. For anything else you bring the two matrices,
and need to know what they are.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Extended and unscented filters" breaks 4: anything that turns or that is seen at an
  angle needs one. Wanted: the extended filter.
