# robust: measurements from sensors that lie now and then

A thermometer with a loose cable says 85 degrees, in a freezer. One such reading in a day
and the average is wrong; one such reading in a loop and the compressor runs all night. A
fixed limit helps until the day when the right value is outside it.

This library looks at how the readings themselves behave. It throws out the one that does
not belong. It finds the opposite too: a change so small that every single reading still
looks normal. And it tells you the time that 99 of 100 visitors waited, without a list of
the visits. Each takes a reading at a time and allocates nothing.

![Power readings that all look alike; a line marks where a rise of 12 W was found, 13 minutes after it began](examples/robust_creep.svg)

## A first program

<!-- example: examples/robust_first.cpp -->
```cpp
// Throws out the readings of a thermometer that cannot be, a reading each minute, in
// hundredths of a degree.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/robust/rolling.hpp>

namespace robust = vtr::robust;

int main() {
  std::array<std::int64_t, 31> by_time, by_size;
  std::array<std::uint64_t, 31> scratch;
  robust::rolling_window last(by_time, by_size, scratch); // the last 31 readings
  const robust::hampel odd(15, 1); // odd: 15 times as far from the middle as readings usually are

  double all = 0, good = 0;
  int minutes = 0, thrown_out = 0;
  for (long long reading; std::scanf("%lld", &reading) == 1; ++minutes) {
    all += double(reading);
    if (odd.outlier(last, reading)) {
      ++thrown_out;
      std::printf("minute %4d: %.2f C thrown out\n", minutes, double(reading) / 100);
    } else {
      good += double(reading);
    }
    last.push(reading);
  }
  std::printf("average: %.2f C, with all of them %.2f C\n", good / (minutes - thrown_out) / 100,
              all / minutes / 100);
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

`outlier` compares a reading with the middle one of the last 31, and with how far the
readings usually are from it. 15 of the 31 can be nonsense and the middle is still among
the real readings, which an average cannot offer. So the four wrong minutes in a row are
found as well, and the freezer's own ups and downs pass.

15 is the number to choose; it is given as a fraction, 15 over 1. For noise like that of
most sensors it is about 10 standard deviations: only what is far out is refused. Without
arguments, `hampel` refuses from 3 on, for when you would rather lose a good reading than
keep a bad one. Link `vtr::robust`.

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
robust::cusum creep(0.5, 8); // ignore half a spread; call when the rest makes 8 spreads
for (std::uint64_t minute = 0; minute < readings; ++minute) {
  const double watts = reading(int(minute));
  std::printf("<circle cx=\"%.1f\" cy=\"%.1f\" r=\"2\" fill=\"#257de0\"/>\n",
              across(double(minute)), down(watts));
  if (const auto alarm = creep.add((watts - usual) / spread, minute); alarm.direction != 0) {
    std::printf("<path stroke=\"#f47230\" stroke-width=\"2.5\" d=\"M%.1f 50V276\"/>"
                "<text x=\"%.1f\" y=\"44\" text-anchor=\"middle\" fill=\"#191919\">minute %d: "
                "%+.0f W since minute %d</text>\n",
                across(double(minute)), across(double(minute)), int(minute), alarm.shift * spread,
                int(alarm.onset));
    break;
  }
}
```

It adds up how far the readings are above the usual value, forgets half a spread each
time, and calls when the sum passes 8; a second sum does the same for readings below. The
spread is one standard deviation. `alarm` says where it began, by how much, and with
`direction` which way, +1 for up. With a sum of 8 it calls without a reason about once in
9,000 readings, six days of minutes, and finds a shift of one spread in 16 on average;
with 5 it takes 10, and calls for nothing once in 500. That is for readings that do not
follow the one before. Where they do, it calls far more often: once in 500 already for a
sum of 8 and a correlation of 0.3 from one to the next. So try it on a good week first, or
count as `examples/robust_rates.cpp` did for these numbers. After an alarm it begins again
from zero, so a change that stays is reported again and again. `cusum` is in
`vtr/robust/change.hpp`.

You need to know the usual value and the spread. Take them from a time when all was well,
with a `weighted_moments normal` from `vtr/robust/moments.hpp`: `normal.add(watts)` for
each, then `normal.mean()`, and the square root of `normal.variance()`. (`exact_moments`
beside it is for integers, and drops what is behind the point.) They stay as they are from
then on, so a thermostat that somebody turns is an alarm too.

What `hampel` throws out should not get here. Number the readings that you do add, 0, 1, 2
and so on: a gap in the numbers makes the shift come out too small.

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

**It refuses everything after a real change.** Push every reading into the window, the
refused ones too. It is tempting to keep the window clean, and then it never learns that
the world has changed:

<!-- example: examples/robust_trouble.cpp#moved -->
```cpp
// The freezer is set from -18.00 C to -22.00 C, and stays there for 16 hours.
const robust::hampel odd(15, 1);
filter all, accepted;
int refused_all = 0, refused_accepted = 0;
for (int minute = 0; minute < 1000; ++minute) {
  const std::int64_t reading = (minute < 40 ? -1800 : -2200) + minute % 9;
  refused_all += odd.outlier(all.last, reading);
  all.last.push(reading); // as in the first program

  if (odd.outlier(accepted.last, reading))
    ++refused_accepted;
  else
    accepted.last.push(reading); // looks tidier, and is wrong
}
std::printf("window of all readings:      %3d refused\n", refused_all);
std::printf("window of the accepted ones: %3d refused\n", refused_accepted);
```

**It refuses a reading that is nearly the same.** When more than half of the window is the
same reading, the usual distance is zero. One unit is taken in its place, here a hundredth
of a degree, and what is 15 of them away is a wild one: a sensor with steps of 0.10 C is
refused at its second step. Give the step, times 4, as the third argument:

<!-- example: examples/robust_trouble.cpp#still -->
```cpp
// A thermometer with steps of 0.10 C shows -18.00 C for half an hour, and then -17.80 C.
filter still;
for (int minute = 0; minute < 31; ++minute)
  still.last.push(-1800);
const robust::hampel in_steps(15, 1, 4 * 10); // 4 times the step of the readings
std::printf("two steps after a still half hour: %s, or %s when told of the steps\n",
            odd.outlier(still.last, -1780) ? "refused" : "accepted",
            in_steps.outlier(still.last, -1780) ? "refused" : "accepted");
```

<!-- output: examples/robust_trouble.out -->
```text
window of all readings:       16 refused
window of the accepted ones: 960 refused
two steps after a still half hour: refused, or accepted when told of the steps
100 of 100 wrong readings caught
14 of 99900 good ones refused, 14 of them in the first half hour
```

The sums of a `cusum` or a `p2_quantile` do not survive a NaN, and nothing reports it:
from then on there is no alarm and no sensible answer. Check for it before you add. The
first three readings are never refused, as there is too little to compare them with.

## Testing your program

Put wrong readings into good ones, and count both mistakes, not only the one that you
thought of:

<!-- example: examples/robust_trouble.cpp#count -->
```cpp
std::mt19937 random(1);
int caught = 0, false_alarms = 0, early = 0;
for (int sensor = 0; sensor < 100; ++sensor) { // each has one wrong reading in 1000
  filter f;
  const int wrong = 100 + int(random() % 900);
  for (int minute = 0; minute < 1000; ++minute) {
    const std::int64_t good = -1800 + int(random() % 41) - 20; // 0.20 C to each side
    const std::int64_t reading = minute == wrong ? 8500 : good;
    if (odd.outlier(f.last, reading)) {
      caught += minute == wrong;
      false_alarms += minute != wrong;
      early += minute != wrong && !f.last.full();
    }
    f.last.push(reading);
  }
}
std::printf("%d of 100 wrong readings caught\n", caught);
std::printf("%d of 99900 good ones refused, %d of them in the first half hour\n", false_alarms,
            early);
```

The last two lines of the output above are the result. All the false alarms came while the
window was still filling: three readings that happen to be alike say little about the
fourth. Where that matters, ask `last.full()` first.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

This project's GPS-disciplined oscillator uses `cusum` to notice when a time source has
begun to drift away. The methods are the well-known ones, tested against exact answers.
What makes the window awkward is that its memory is yours and its numbers are integers.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `robust::rolling_window last(by_time, by_size, scratch);` breaks 1: three arrays that
  the reader has to declare and never uses. Wanted: `robust::rolling_window<31> last;`.
- `const robust::hampel odd(15, 1);` breaks 2: a fraction in units of a typical distance.
  Wanted: `robust::hampel odd{.sigmas = 10, .step = 10}`.
- "A NaN stays" breaks 3: one bad number ends the watching, and nothing says so. Wanted:
  `creep.add` that leaves it out and counts it.
- "rolling windows over doubles" breaks 4: most readings are not integers, and the reader
  has to scale them. Wanted: the window for `double`.
