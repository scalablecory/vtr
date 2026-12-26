# robust: measurements from sensors that lie now and then

A thermometer with a loose cable says 85 degrees, in a freezer. One such reading in a day
and the average is wrong; one such reading in a loop and the compressor runs all night. A
fixed limit helps until the day when the right value is outside it.

This library looks at how the readings themselves behave. It throws out the one that does
not belong. It finds the opposite too: a change so small that every single reading still
looks normal. And it tells you the time that 99 of 100 visitors waited, without a list of
the visits. Each takes a reading at a time and allocates nothing.

![Power readings that all look alike; a line marks where a rise of 12 W was found, 13
minutes after it began](examples/robust_creep.svg)

## A first program

<!-- example: examples/robust_first.cpp -->
```cpp
// Throws out the readings of a thermometer that cannot be, a reading each minute, in degrees.
#include <cstdio>
#include <vtr/robust/outliers.hpp>

namespace robust = vtr::robust;

int main() {
  robust::outliers<31> odd({.sigmas = 10, .step = 0.01}); // it shows hundredths of a degree
  double all = 0, good = 0;
  int minutes = 0, thrown_out = 0;
  for (double celsius; std::scanf("%lf", &celsius) == 1; ++minutes) {
    all += celsius;
    if (odd.add(celsius)) {
      ++thrown_out;
      std::printf("minute %4d: %.2f C thrown out\n", minutes, celsius);
    } else {
      good += celsius;
    }
  }
  if (!std::feof(stdin) || minutes == 0)
    return std::fprintf(stderr, "reading %d is no number\n", minutes + 1), 1;
  std::printf("average: %.2f C, with all of them %.2f C\n", good / (minutes - thrown_out),
              all / minutes);
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the average"), 1;
}
```

<!-- output: examples/robust_first.out -->
```text
minute  200: 85.00 C thrown out
minute  640: 85.00 C thrown out
minute  641: 85.00 C thrown out
minute  642: 85.00 C thrown out
minute  643: 85.00 C thrown out
minute  900: -127.00 C thrown out
minute 1100: 85.00 C thrown out
average: -18.00 C, with all of them -17.65 C
```

`add` compares a reading with the middle one of the last 31, and with how far the readings
usually are from it. 15 of the 31 can be nonsense and the middle is still among the real
readings, which an average cannot offer. So the four wrong minutes in a row are found as
well, and the freezer's own ups and downs pass.

10 is the number to choose, in standard deviations: only what is far out is refused. With
3 you would rather lose a good reading, about one in a hundred, than keep a bad one.
`step` is the smallest change that the sensor can show. Both have to be given: if one of
them is missing, the program stops at the start. Link `vtr::robust`.

What stays wrong for more than 15 readings looks like a real change, and is believed: of
an hour at 85 C, 44 minutes would have passed. A value that the sensor only shows when it
is broken is better refused by name, before this.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Find a change that no reading shows

Look at the picture without the line: is there anything at minute 300? The machine draws
12 watts more from there on, about as much as its readings jump about anyway. Each is
nothing special. That they keep being high is.

<!-- example: examples/robust_creep.cpp#creep -->
```cpp
robust::creep watch({.usual = usual, .spread = spread}); // 400 W and 10 W
for (int minute = 0; minute < readings; ++minute) {
  const double watts = reading(minute);
  std::printf("<circle cx=\"%.1f\" cy=\"%.1f\" r=\"2\" fill=\"#257de0\"/>\n", across(minute),
              down(watts));
  if (const auto found = watch.add(watts)) {
    std::printf("<path stroke=\"#f47230\" stroke-width=\"2.5\" d=\"M%.1f 50V276\"/>"
                "<text x=\"%.1f\" y=\"44\" text-anchor=\"middle\" fill=\"#191919\">minute %d: "
                "%+.0f W for %d minutes now</text>\n",
                across(minute), across(minute), minute, found->by, int(found->readings_ago));
    break;
  }
}
```

It adds up how far the readings are above the usual value, forgets half a spread each
time, and calls when the sum passes 8 spreads; a second sum does the same for readings
below. The spread is one standard deviation. What it returns says by how much the readings
are off, with a minus if they are lower, and how many readings ago that began. `creep` is
in `vtr/robust/creep.hpp`.

With a sum of 8 it calls without a reason about once in 9,000 readings, six days of
minutes, and finds a shift of one spread in 16 on average; with 5 (`.call = 5`) it takes
10, and calls for nothing once in 500. That is for readings that do not follow the one
before. Where they do, it calls far more often: once in 500 already for a sum of 8 and a
correlation of 0.3 from one to the next. So try it on a good week first, or count as
`examples/robust_rates.cpp` did for these numbers. After a call it begins again from zero,
so a change that stays is reported again and again.

You need to know the usual value and the spread. Take them from a time when all was well,
with a `weighted_moments normal` from `vtr/robust/moments.hpp`: `normal.add(watts)` for
each, then `normal.mean()`, and the square root of `normal.variance()`. (`exact_moments`
beside it is for integers, and drops what is behind the point.) They stay as they are from
then on, so a thermostat that somebody turns is an alarm too.

What `outliers` throws out should not get here: one wild reading is enough for a call.

## Ask for the slowest hundredth, and keep nothing

The average waiting time is a time that hardly anybody waits. Ask instead what half of
the visitors had, and what the unlucky ones got:

<!-- example: examples/robust_slow.cpp#slow -->
```cpp
robust::weighted_moments every;
robust::p2_quantile half(0.5), most(0.99);
for (double ms; std::scanf("%lf", &ms) == 1;) {
  every.add(ms);
  half.add(ms);
  most.add(ms);
  kept.push_back(ms);
}
if (!std::feof(stdin) || kept.empty())
  return std::fprintf(stderr, "time %zu is no number\n", kept.size() + 1), 1;
std::printf("average              %6.1f ms\n", every.mean());
std::printf("half were faster than %5.1f ms\n", half.value());
std::printf("99%% were faster than %6.1f ms\n", most.value());
```

<!-- output: examples/robust_slow.out -->
```text
average                30.0 ms
half were faster than  20.3 ms
99% were faster than  320.2 ms
sorted, it is 20.3 and 320.2 ms
```

A hundred thousand times went by, and each `p2_quantile` (`vtr/robust/quantile.hpp`) kept
176 bytes. It is an estimate, and here a very good one. For the slowest hundredth it needs
some thousands of values: of 200 tries with times like these, the worst was 44% off after
1000 of them, 8% after 3000, and 2% after 10,000. Nor is it good where the times grow as
the day goes on, or come in separate heaps with nothing between them. For the last word,
sort.

## When it goes wrong

**It refuses good readings after a real change.** Half a window of them, and then it has
learned that the world has changed:

<!-- example: examples/robust_trouble.cpp#moved -->
```cpp
// The freezer is set from -18 C to -22 C, and stays there for 16 hours.
robust::outliers<31> odd({.sigmas = 10, .step = 0.01});
int refused = 0;
for (int minute = 0; minute < 1000; ++minute)
  refused += odd.add((minute < 40 ? -18 : -22) + 0.01 * (minute % 9));
std::printf("after a real change: %d good readings refused\n", refused);
```

**It refuses a reading that is nearly the same.** When more than half of the window is the
same reading, the usual distance is zero, and `step` is taken in its place. If the step
you give is smaller than the sensor's, its second step after a quiet time is refused:

<!-- example: examples/robust_trouble.cpp#still -->
```cpp
// A thermometer with steps of 0.1 C shows -18.0 C for half an hour, and then -17.8 C.
robust::outliers<31> wrong_step({.sigmas = 10, .step = 0.01}),
    right_step({.sigmas = 10, .step = 0.1});
for (int minute = 0; minute < 31; ++minute)
  if (wrong_step.add(-18.0) || right_step.add(-18.0))
    std::puts("not reached");
std::printf("two steps after a still half hour: %s, or %s when told of the steps\n",
            wrong_step.add(-17.8) ? "refused" : "accepted",
            right_step.add(-17.8) ? "refused" : "accepted");
```

**A sensor answers with something that is no number.** `outliers` says of a NaN or an
infinity that it cannot be, `creep` passes over it, and neither keeps it. Both count them.
Look at `not_numbers()` now and then: a sensor that says nothing else has no change to
find.

<!-- example: examples/robust_trouble.cpp#hole -->
```cpp
// The meter answers "nan" each third minute, and the machine draws 12 W more from the start.
robust::creep watch({.usual = 400, .spread = 10});
for (int minute = 0; minute < 60; ++minute)
  if (const auto found = watch.add(minute % 3 == 2 ? NAN : 412)) {
    std::printf("minute %d: %+.0f W since %d readings ago, and %d were no number\n", minute,
                found->by, int(found->readings_ago), int(watch.not_numbers()));
    break;
  }
```

<!-- output: examples/robust_trouble.out -->
```text
after a real change: 16 good readings refused
two steps after a still half hour: refused, or accepted when told of the steps
minute 16: +12 W since 12 readings ago, and 5 were no number
100 of 100 wrong readings caught
16 of 99900 good ones refused, 16 of them in the first half hour
```

A `p2_quantile` and a `weighted_moments` do not look: from the first NaN on there is no
sensible answer, and nothing reports it. Check before you add. And the first three
readings are never refused by `outliers`, as there is too little to compare them with.

## Testing your program

Put wrong readings into good ones, and count both mistakes, not only the one that you
thought of:

<!-- example: examples/robust_trouble.cpp#count -->
```cpp
std::mt19937 random(1);
int caught = 0, false_alarms = 0, early = 0;
for (int sensor = 0; sensor < 100; ++sensor) { // each has one wrong reading in 1000
  robust::outliers<31> f({.sigmas = 10, .step = 0.01});
  const int wrong = 100 + int(random() % 900);
  for (int minute = 0; minute < 1000; ++minute) {
    const double good = -18 + 0.01 * (int(random() % 41) - 20); // 0.20 C to each side
    const bool filled = f.full();
    if (f.add(minute == wrong ? 85 : good)) {
      caught += minute == wrong;
      false_alarms += minute != wrong;
      early += minute != wrong && !filled;
    }
  }
}
std::printf("%d of 100 wrong readings caught\n", caught);
std::printf("%d of 99900 good ones refused, %d of them in the first half hour\n", false_alarms,
            early);
```

The last two lines of the output above are the result. All the false alarms came while the
window was still filling: three readings that happen to be alike say little about the
fourth. Where that matters, ask `full()` first.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The methods are the well-known ones, tested against their definitions and by counting.
This project's GPS-disciplined oscillator uses `cusum`, the part beneath `creep`, to
notice when a time source has begun to drift away. Such parts stay for programs like it:
`rolling_window` and `hampel` with exact integers, in memory of your own, and `cusum` for
numbers that you have divided by their spread yourself.

It does not find a change of the spread, only one of the level.
