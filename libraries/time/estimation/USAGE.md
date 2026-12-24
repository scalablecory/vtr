# estimation: what you cannot measure, from what you can

The gauge of the oil tank is good to ten litres, and you want to know when it will be
empty. The network tells your computer the time with an error of some milliseconds, a
different one each time, and then it goes down for an hour. The house has one electricity
meter and twelve things that are plugged in. In each case the number that you want is in
the readings, spread over many of them.

This library takes the readings one at a time and keeps the best answer so far. The filter
and the line also tell how far off that answer may be, which is the half of it that people
usually leave out.

![A clock's error found from scattered readings; the orange band, right 19 times in 20, widens while the network is down, and closes again](examples/estimation_network.svg)

## A first program

<!-- example: examples/estimation_first.cpp -->
```cpp
// Says when a tank will be empty, and how sure that is, from a poor gauge read each hour.
#include <cmath>
#include <cstdio>
#include <vtr/estimation/regression.hpp>

namespace estimation = vtr::estimation;

int main() {
  const double litres[] = {803, 781, 789, 770, 757, 771, 735, 741, 727, 713, 721, 699,
                           678, 694, 668, 657, 665, 641, 643, 620, 631, 607, 598, 604};
  const double gauge = 10; // it is off by about this much, one way or the other

  estimation::weighted_line level;
  double hour = 0;
  for (const double reading : litres)
    level.add(hour++, reading, 1 / (gauge * gauge));

  const double empty = -level.predict(0) / level.slope();
  const double sure = 2 * std::sqrt(level.predict_variance(empty)) / std::fabs(level.slope());
  std::printf("loses %.1f litres an hour; empty at hour %.0f, give or take %.0f\n", -level.slope(),
              empty, sure);
}
```

<!-- output: examples/estimation_first.out -->
```text
loses 8.9 litres an hour; empty at hour 90, give or take 5
```

`weighted_line` is a straight line through the readings, and no reading is stored. The
weight says how much to trust each one, so a second and better gauge can simply join in
with a weight of its own. With a weight of one over the error squared, `predict_variance`
is in real units, and twice its square root holds about 19 times in 20.

That holds when each reading is wrong by an amount of its own. A gauge that sticks, or
always reads high, is off by more than this says: with errors that last some ten hours it
held for 6 tanks in 10. And it is the error of the gauge only. Nobody can say from this
whether the tank will be used in the same way tomorrow. Link `vtr::estimation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Follow something that moves by itself

The picture is a computer's clock. Its error grows by some microseconds each second, and
how many changes slowly, with the temperature for example. A straight line would hold on
to yesterday. The Kalman filter forgets as fast as the clock can change, and no faster:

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
again with the first few readings.

`wander` holds how much the clock changes by itself. The example has
`estimation::clock_noise{.q1 = 1e-10, .q2 = 1e-15}` for the crystal of a computer. By the
first the time jitters, by 10 us in a second (its square root, 1e-5) and by 77 us in a
minute (that times the square root of 60). By the second the rate wanders, in the same way
by 0.03 ppm in a second and 0.24 ppm in a minute. `fit_noise` finds both from the numbers
that `vtr::stability` measures.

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
starts again after 8 refused: knows after 7 minutes
never starts again:           knows after 809 minutes
949 of 1000 tanks were empty within the time given
```

(`fresh()` gives a new filter, begun like the one above, and `offset_only` is `{{1, 0}}`.)
About 1 is right. Far above, the readings are worse than it was told, as at 24 here, or
the clock changes more than `wander` says; far below, the reverse. Watch this number in a
program that runs for long; `robust::nis_monitor` does.

**It is sure of a wrong answer from the start.** `init` returns false, and leaves a filter
that is certain of 0, when a variance is 0 or negative. `{1, 0}`, for "the rate is known",
does that: a clock that was 1 s off was said to be right within 0.2 ms after the first
reading. Look at what `init` returns, and give what you know a small variance, not none.

**It refuses what is true.** `update` believes each reading, so people look with `preview`
first and leave out what is far off. Then somebody sets the clock, and all readings are
far off from now on:

<!-- example: examples/estimation_trouble.cpp#refuse -->
```cpp
// Refuses readings that are 5 times further off than expected. At minute 100 somebody sets the
// clock 1 s ahead. Gives the minutes until the filter knows, or -1 if it does not in a week.
int minutes_lost(int give_up_after) {
  auto clock = fresh();
  int refused = 0;
  for (int minute = 0; minute < 7 * 1440; ++minute) {
    clock.predict(estimation::clock_transition2(60), estimation::clock_process_noise2(wander, 60));
    const double reading = (minute < 100 ? 0 : 1) + 0.005 * noise();
    const auto seen = clock.preview(offset_only, reading, 25e-6);
    if (seen.residual * seen.residual > 25 * seen.variance) {
      if (++refused < give_up_after)
        continue;
      clock = fresh(); // so many cannot all be wrong
    }
    refused = 0;
    clock.update(offset_only, reading, 25e-6);
    if (minute >= 100 && std::fabs(clock.state()[0] - 1) < 0.01)
      return minute - 100;
  }
  return -1;
}
```

`preview` tells what `update` would find, and changes nothing. `residual` is the reading
less what was expected, and `variance` how large its square should be, with the error of
the reading in it; 25 is 5 squared.

Without a way to give up, this one was wrong for 13 hours, until its own doubt had grown
enough.

A NaN in a reading stays in the filter for good, and passes the test above, because each
comparison with it is false: check `std::isfinite` first. A line has no slope before it
has two different places: the division gives a NaN or an infinity, not an error.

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

The last line of the output above has it: 949 of 1000, and 19 in 20 would be 950.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

This project's network time client steers the clock with this filter, and its
GPS-disciplined oscillator with the one of three numbers. It was made for clocks. For
anything else you bring the two matrices, and need to know what they are.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `clock.predict(estimation::clock_transition2(60), estimation::clock_process_noise2(wander, 60));`
  breaks 2: two functions with a 2 in their name, and the 60 twice. Wanted:
  `clock.pass(60s)` on an `estimation::clock_filter`.
- `clock.init({}, vtr::linalg::matrix<2, 2>::diagonal({1, 1e-8}));` breaks 2: variances,
  squared by the reader, and a `bool` that nobody looks at when they are refused. Wanted:
  `{.offset_within = 1.0, .rate_within = 1e-4}`.
- `if (seen.residual * seen.residual > 25 * seen.variance) {` breaks 1: every user has to
  write the test, and the way out of it. Wanted: `clock.update_unless_absurd(reading)`.
- "Extended and unscented filters" breaks 4: anything that turns or that is seen at an
  angle needs one. Wanted: the extended filter.
