# oscillator: know your crystal, and leave it alone for a week

The quartz crystal in a watch, a logger or the clock chip of a board (the 32 kHz kind) is
cut to run fastest at room temperature. Put it outdoors for the winter and near freezing
it loses a second a day. The usual cure is to ask a better clock often. When there is
none, in a field, a boat or a tunnel, a thermometer will do: the crystal does nearly the
same thing each time that it is as cold.

This library learns what that is while a better clock is there, and tells you the rate
from then on, and how sure it is. For a machine with a GPS receiver and more than one
oscillator, it also watches how steady each one is and says which to use now.

![A week alone: 4 seconds off at last week's rate, 24 ms when corrected for the
temperature](examples/oscillator_alone.svg)

## A first program

A logger was indoors for a week, next to a computer with a good clock. Each ten minutes it
noted how far off it was, and the temperature.

<!-- example: examples/oscillator_first.cpp -->
```cpp
// Learns how a clock's rate follows the temperature. Reads a line for each comparison with a
// better clock: seconds since the start, how far ahead the clock was (s), and the temperature.
#include <cstdio>
#include <vtr/oscillator/crystal.hpp>

using namespace vtr;

int main() {
  oscillator::crystal clock(
      {.kind = oscillator::watch_crystal, .compared_to = timebase::ms(1)}); // how well you compare

  double now = -1, off, celsius;
  while (std::scanf("%lf %lf %lf", &now, &off, &celsius) == 3)
    clock.compare(
        {.at = timebase::s(now), .offset = timebase::ahead(timebase::s(off)), .celsius = celsius});
  if (!std::feof(stdin) || now < 0)
    return std::fputs("each line has to have three numbers\n", stderr), 1;

  const auto day = timebase::s(86'400);
  std::puts("at       gains in a day");
  for (const int degrees : {0, 5, 10, 15, 20, 25}) {
    const auto then = clock.predict(timebase::s(now), degrees);
    std::printf("%2d C     %+.3f s, give or take %.3f%s\n", degrees,
                then.rate.gained_in(day).ahead().seconds(), then.within.of(day).seconds(),
                then.seen ? "" : "  (it was never like that)");
  }
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the table"), 1;
}
```

<!-- output: examples/oscillator_first.out -->
```text
at       gains in a day
 0 C     -1.196 s, give or take 0.010  (it was never like that)
 5 C     -0.515 s, give or take 0.005  (it was never like that)
10 C     +0.014 s, give or take 0.002
15 C     +0.392 s, give or take 0.001
20 C     +0.619 s, give or take 0.001
25 C     +0.695 s, give or take 0.002
```

At 25 C it gains two thirds of a second in a day, near 10 C it happens to be right, and
below that it loses. The week was between 9 and 25 C: nobody measured the lines for 0 and
5 C, which are calculated from the curve and say so.

"Give or take" held 19 times in 20 when we counted, with 1800 made-up crystals in warm and
cold places. They follow the model's curve, a parabola. A real 32 kHz crystal follows it
closely, not exactly, so give more trust to temperatures that it has seen than to others.

`.compared_to` is by how much one comparison is typically off. With comparisons good to 1
ms, the rate at 5 C came out right to 0.005 s a day after a week for 19 of 20 crystals,
and with 50 ms to 0.08 s. The temperature that goes with a comparison is that of the time
since the one before. `.thermometer` is how much your thermometer jitters, 0.1 K if you
say nothing; that it always shows two degrees too much does no harm, if you ask with the
same one.

`predict` wants the time as well as the temperature, because crystals age, and it goes on
with the ageing that it saw. If you have measured rates and not offsets, add them up: the
offset grows by the rate times the seconds. Link `vtr::oscillator`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Go without the better clock

Then it goes out into the field. Add up what the clock must have gained, at the
temperature of each ten minutes, and you know how far it is off by now:

<!-- example: examples/oscillator_alone.cpp#alone -->
```cpp
oscillator::crystal clock({.kind = oscillator::watch_crystal, .compared_to = timebase::ms(1)});
double start = 0, rate = 0;                 // the first week's average
double last = 0, by_rate = 0, by_model = 0; // how far ahead we take the clock to be, in s

for (double now, off, celsius; std::scanf("%lf %lf %lf", &now, &off, &celsius) == 3;) {
  if (now <= 7 * day) {
    clock.compare({.at = timebase::s(now),
                   .offset = timebase::ahead(timebase::s(off)),
                   .celsius = celsius});
    start = now == 0 ? off : start;
    rate = now > 0 ? (off - start) / now : 0;
    by_rate = by_model = off;
  } else { // the better clock is gone; `off` is only for the picture
    const auto runs = clock.predict(timebase::s(now), celsius).rate;
    by_rate += rate * (now - last);
    by_model += runs.gained_in(timebase::s(now - last)).ahead().seconds();
    steady.add(now, off - by_rate);
    corrected.add(now, off - by_model);
    at_last = off - by_model;
  }
  last = now;
}
```

The second week was up to 9 degrees colder. The average rate of the first week was no
longer true, and the clock lost four seconds. Corrected, it was 24 ms off. What is left is
mostly what no thermometer sees, as a crystal wanders by itself, and it grows with the
weeks.

The crystals of some megahertz that drive a processor follow another curve, which this one
fits only over a small range. `oscillator::crystal_kind` has the five numbers and the
wander that `watch_crystal` is made of, for a kind of your own.

## Use the better of two oscillators

A board has two, and either may start to fail. Compare both with one reference, better
than either, and ask which is the steadier now, over the time that you care about:

<!-- example: examples/oscillator_choose.cpp#choose -->
```cpp
static oscillator::steadiest<2> best({.over = timebase::s(16)});
std::optional<std::size_t> before;

char line[64];
for (int now = 0; std::fgets(line, sizeof line, stdin); ++now) {
  std::optional<timebase::offset> first, second; // nothing without a pulse
  double a, b;
  char more;
  if (std::sscanf(line, "%lf %lf %c", &a, &b, &more) == 2) {
    first = timebase::ahead(timebase::ps(a));
    second = timebase::ahead(timebase::ps(b));
  } else if (const std::string_view no(line); no != "-\n" && no != "-") { // "1,5 2,5", say
    std::printf("second %4d: neither two numbers nor -\n", now);
    return 1;
  }
  const auto use = best.add({first, second});
  if (use != before)
    std::printf("second %4d: %s\n", now,
                !use        ? "cannot tell"
                : *use == 0 ? "the first"
                            : "the second");
  before = use;
}
```

<!-- output: examples/oscillator_choose.out -->
```text
second   61: the first
second 3028: the second
second 6000: cannot tell
second 6062: the second
```

The first began to fail at second 3000, and was dropped 28 seconds later. `add` stays with
what it has unless another is 1.2 times better (`.margin`), so two that are equally good
seldom take turns. It judges by the last 1024 seconds, and takes 16 KB for each
oscillator, hence the `static`.

The reference here is perfect. The pulse of a GPS receiver jitters by some nanoseconds,
the same for both, and hides what is smaller. In twenty simulated runs, a failure like
this was usually noticed within a minute with a perfect reference, after nine minutes with
jitter of 1 ns, and with 5 ns mostly not at all in the 50 minutes that were left. The
jitter counts for less over longer times (`.over`, up to 511 seconds), and a receiver that
reports a correction for each pulse helps too.

At second 6000 a pulse is missing. It answers "cannot tell" for a minute and then goes on,
instead of taking a hole for a jump: it needs twice the time asked for, and 30 seconds
more. With a pulse lost every few minutes, the longer times never get an answer.

`vtr/oscillator/statistics.hpp` has the layer below, with more than one time and more
statistics for each oscillator (`pps_statistics`, `selector`).

## When it goes wrong

**It is very unsure, and the temperature was never like that.** The same program, for a
week in a cellar at 12 C:

<!-- output: examples/oscillator_cellar.out -->
```text
at       gains in a day
 0 C     -0.554 s, give or take 1.939  (it was never like that)
 5 C     -0.160 s, give or take 1.128  (it was never like that)
10 C     +0.110 s, give or take 0.321  (it was never like that)
15 C     +0.258 s, give or take 0.482  (it was never like that)
20 C     +0.282 s, give or take 1.284  (it was never like that)
25 C     +0.184 s, give or take 2.088  (it was never like that)
```

A crystal that has never been warm has not shown what it does then. This is little more
than what the data sheet of any watch crystal says. Let the week of learning have some
cold and some warmth in it.

**It is sure and wrong.** The temperature moved only with the time of day while something
else did too, such as the load on the power supply: the model puts it all down to the
temperature. Or somebody set the clock while it learned. Such a jump looks like a
different crystal, and nothing here takes it out: from then on, add what was changed to
the offset. For single readings that cannot be, there is `outliers` in
[robust](../robust/USAGE.md).

**`compare` returns false.** The comparison had a value that is no number, or a time that
is not after the last one's. It is left out, and `left_out()` counts them.

**The program stops at once.** `.compared_to` was zero, or `.over` was not a whole number
of seconds from 1 to 511. `valid()` of the configuration says it beforehand.

If you have no thermometer, leave the temperature out of both calls. You get the rate and
the ageing, and "give or take" is then for a clock that stays as warm as it is.

## Testing your program

Make up crystals for which you know the answer. Do not only look whether it is close;
count how often it is within what was promised:

<!-- example: examples/oscillator_known.cpp#known -->
```cpp
clocksim::normal_source noise(1);
int within = 0;
for (int i = 0; i < 1000; ++i) {
  const auto rate = [&](double celsius) { // from -20 to +20 ppm, a curve about 20 to 30 C
    return (i - 499.5) * 0.04e-6 - 0.035e-6 * std::pow(celsius - 20 - i % 11, 2);
  };
  oscillator::crystal clock({.kind = oscillator::watch_crystal, .compared_to = timebase::ms(1)});
  double off = 0, celsius = 17;
  for (int minute = 0; minute <= 7 * 24 * 60; minute += 10) { // a week, day and night
    clock.compare({.at = timebase::s(minute * 60),
                   .offset = timebase::ahead(timebase::s(off) + timebase::ms(noise.normal())),
                   .celsius = celsius});
    celsius = 17 + 6 * std::sin(minute * 6.283 / (24 * 60));
    off += rate(celsius) * 600;
  }
  const auto cold = clock.predict(timebase::s(7 * 86'400), 5);
  within += std::fabs(cold.rate.fast().fraction() - rate(5)) <= cold.within.fraction();
}
std::printf("%d of 1000 crystals ran at 5 C as it said\n", within);
```

<!-- output: examples/oscillator_known.out -->
```text
971 of 1000 crystals ran at 5 C as it said
```

`vtr::clocksim` has oscillators that wander and age like real ones.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The model does in three calls what people do with a spreadsheet and a refrigerator. It is
compared with an independent implementation in 50 digits. It has been tried on simulated
oscillators only, and nothing in this project uses it yet.

`oscillator::model` in `vtr/oscillator/model.hpp` is an older way to the same, without an
uncertainty; `crystal` is the one to take.
