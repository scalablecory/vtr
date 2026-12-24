# oscillator: know your crystal, and leave it alone for a week

The quartz crystal in a watch, a logger or the clock chip of a board (the 32 kHz kind) is
cut to run fastest at room temperature. Put it outdoors for the winter and near freezing
it loses a second a day. The usual cure is to ask a better clock often. When there is
none, in a field, a boat or a tunnel, a thermometer will do: the crystal does nearly the
same thing each time that it is as cold.

This library learns what that is while a better clock is there, and tells you the rate
from then on. For a machine with a GPS receiver and more than one oscillator, it also
watches how steady each one is and says which to use now.

![A week alone: 4 seconds off at last week's rate, 24 ms when corrected for the temperature](examples/oscillator_alone.svg)

## A first program

A logger was indoors for a week, next to a computer with a good clock. Each ten minutes it
noted how far off it was, and the temperature.

<!-- example: examples/oscillator_first.cpp -->
```cpp
// Learns how a clock's rate follows the temperature. Reads a line for each comparison with a
// better clock: seconds since the start, how far the clock was off (s), and the temperature.
#include <cstdio>
#include <vtr/oscillator/model.hpp>

namespace oscillator = vtr::oscillator;

int main() {
  oscillator::model clock;

  double now, off, celsius;
  while (std::scanf("%lf %lf %lf", &now, &off, &celsius) == 3)
    clock.pulse(now, off, celsius);

  std::puts("at       gains in a day");
  for (const int degrees : {0, 5, 10, 15, 20, 25})
    std::printf("%2d C     %+.2f s\n", degrees, clock.frequency(now, degrees) * 86400);
}
```

<!-- output: examples/oscillator_first.out -->
```text
at       gains in a day
 0 C     -1.20 s
 5 C     -0.52 s
10 C     +0.01 s
15 C     +0.39 s
20 C     +0.62 s
25 C     +0.69 s
```

At 25 C it gains two thirds of a second in a day, near 10 C it happens to be right, and
below that it loses. The week was between 9 and 25 C: the lines for 0 and 5 C are
calculated from the curve, and nobody measured them.

`off` is positive when the clock is ahead, and `frequency` when it gains: seconds in each
second, so 1e-6 is 1 ppm. The temperature that goes with a comparison is that of the time
since the one before. If you have measured rates and not offsets, add them up: `off` grows
by the rate times the seconds.

`model` has settings for how large each effect may be and how well you compare. Leave them
alone: in our trials with watch crystals the defaults did as well as true values or
better. `phase_noise`, how well you compare, made the model hold on to its first guess for
weeks when it was the only one that was set.

How well you compare matters itself: with comparisons good to 1 ms, the rate at 5 C came
out right to 0.01 s a day after a week for 19 of 20 made-up crystals, and with 50 ms to
0.35 s. `frequency` wants
the time as well as the temperature, because crystals age, and the model goes on with the
ageing that it saw. A week shows little of it, so do not ask for a date months ahead. Link
`vtr::oscillator`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Go without the better clock

Then it goes out into the field. Add up what the clock must have gained, at the
temperature of each ten minutes, and you know how far it is off by now:

<!-- example: examples/oscillator_alone.cpp#alone -->
```cpp
oscillator::model clock;
double start = 0, rate = 0;                 // the first week's average
double last = 0, by_rate = 0, by_model = 0; // how far off we take the clock to be

for (double now, off, celsius; std::scanf("%lf %lf %lf", &now, &off, &celsius) == 3;) {
  if (now <= 7 * day) {
    clock.pulse(now, off, celsius);
    start = now == 0 ? off : start;
    rate = now > 0 ? (off - start) / now : 0;
    by_rate = by_model = off;
  } else { // the better clock is gone; `off` is only for the picture
    by_rate += rate * (now - last);
    by_model += clock.frequency(now, celsius) * (now - last);
    steady.add(now, off - by_rate);
    corrected.add(now, off - by_model);
    at_last = off - by_model;
  }
  last = now;
}
```

The second week was up to 9 degrees colder. The average rate of the first week was no
longer true, and the clock lost four seconds. Corrected, it was 24 ms off. Of 300 such
made-up crystals half were within 13 ms, and the worst was 60 ms off. What is left is what
no thermometer sees, as a crystal wanders by itself. It takes good comparisons, to 10 us
here; with some that are only good to 50 ms, half a second is usual.

They were made to follow the model's curve, a parabola. A real 32 kHz crystal follows it
closely, not exactly, so let the week of learning have some cold in it too. The crystals
of some megahertz that drive a processor follow another curve, which this one fits only
over a small range.

## Use the better of two oscillators

A board has two, and either may start to fail. Compare both with one reference, better
than either, and ask which is the steadier now, over the time that you care about:

<!-- example: examples/oscillator_choose.cpp#choose -->
```cpp
// How steady each was over the last 1024 seconds, looked at over 1, 2, 4, ... 64 seconds.
using steadiness = oscillator::pps_statistics<7, 1024>;
static steadiness first, second;
const std::array<const steadiness*, 2> both{&first, &second};
oscillator::selector best; // changes its mind for one that is 1.2 times better
constexpr std::size_t over_16_s = 4;

char line[64];
for (int now = 0; std::fgets(line, sizeof line, stdin); ++now) {
  long long a, b;
  if (std::sscanf(line, "%lld %lld", &a, &b) == 2) {
    first.push(a);
    second.push(b);
  } else { // no pulse: what comes after it does not continue what was before
    first.gap();
    second.gap();
  }
  const int before = best.current();
  if (const int now_best = best.choose(both, over_16_s); now_best != before)
    std::printf("second %4d: %s\n", now,
                now_best < 0    ? "cannot tell"
                : now_best == 0 ? "the first"
                                : "the second");
}
```

<!-- output: examples/oscillator_choose.out -->
```text
second   61: the first
second 3028: the second
second 6000: cannot tell
second 6062: the second
```

The first began to fail at second 3000, and was dropped 28 seconds later. `choose` stays
with what it has unless another is clearly better, so two that are equally good seldom
take turns.

The reference here is perfect. The pulse of a GPS receiver jitters by some nanoseconds,
the same for both, and hides what is smaller. In twenty simulated runs, a failure like
this was usually noticed within a minute with a perfect reference, after nine minutes with
jitter of 1 ns, and with 5 ns mostly not at all in the 50 minutes that were left. The
jitter counts for less over longer times, which `pps_statistics` takes as its two numbers,
and a receiver that reports a correction for each pulse helps too. Each `steadiness` here
takes 67 KB, hence the `static`, and longer times take more.

At second 6000 a pulse is missing. It answers "cannot tell" for a minute and
then goes on, instead of taking a hole for a jump. With a pulse lost every few minutes,
the longer times never get an answer; `adev(i)` is the number behind the choice, for each
time.

## When it goes wrong

The model always answers, also when it has not learned anything. The same program, for a
week in a cellar at 12 C:

<!-- output: examples/oscillator_cellar.out -->
```text
at       gains in a day
 0 C     +0.53 s
 5 C     +0.30 s
10 C     +0.19 s
15 C     +0.20 s
20 C     +0.34 s
25 C     +0.58 s
```

It is right near 12 C and wrong elsewhere, and does not say so: a crystal that has never
been warm has not shown what it does then. Keep the lowest and the highest temperature
that you gave it, and do not trust an answer far outside. The same goes for a temperature
that moves only with the time of day while something else does too, such as the load on
the power supply: the model puts it all down to the temperature.

A NaN as a reading spoils the model for good, so check what comes from a sensor first. If
you have no thermometer, leave the temperature out of both calls, `pulse(now, off)` and
`frequency(now)`: you get the rate and the ageing.

## Testing your program

Make up crystals, and see whether it finds what you made up:

<!-- example: examples/oscillator_known.cpp#known -->
```cpp
double worst = 0;
for (int i = 0; i < 100; ++i) {
  const auto rate = [&](double celsius) { // from -20 to +20 ppm, a curve about 20 to 30 C
    return (i - 49.5) * 0.4e-6 - 0.035e-6 * std::pow(celsius - 20 - i % 11, 2);
  };
  oscillator::model clock;
  double off = 0, celsius = 0;
  for (int minute = 0; minute <= 7 * 24 * 60; minute += 10) { // a week, day and night
    off += rate(celsius) * 600;
    clock.pulse(minute * 60, off, celsius);
    celsius = 17 + 6 * std::sin(minute * 6.283 / (24 * 60));
  }
  worst = std::max(worst, std::fabs(clock.frequency(7 * 86400, 5) - rate(5)));
}
std::puts(worst < 1e-9 ? "100 crystals: right to 0.001 ppm at 5 C" : "learned wrong");
```

<!-- output: examples/oscillator_known.out -->
```text
100 crystals: right to 0.001 ppm at 5 C
```

This is without noise, on purpose: what is wrong here is wrong in the program. For the
noise of real oscillators there is `vtr::clocksim`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The model does in three calls what people do with a spreadsheet and a refrigerator. It has
been tried on simulated oscillators only, and nothing in this project uses it yet. What is
missing is an answer to "how sure are you", without which the cellar looks as good as the
living room.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `clock.frequency(now, degrees) * 86400` breaks 4: a bare number, whether it was learned
  or made up. Wanted: `clock.predict(now, degrees)` with an uncertainty.
- `const std::array<const steadiness*, 2> both{&first, &second};` breaks 1: pointers to
  look after, and the choice is an index into them. Wanted: `best.choose(first, second)`.
- `using steadiness = oscillator::pps_statistics<7, 1024>;` breaks 4: 67 KB for each
  oscillator, too much for many a board, because it keeps four statistics and the choice
  reads one. Wanted: only what `choose` needs.
- `constexpr std::size_t over_16_s = 4;` breaks 2: the time is asked for by its place in
  the row 1, 2, 4, 8, 16. Wanted: the seconds as the argument.
- Held by the release check: `vtr/oscillator/model.hpp model_config`.
