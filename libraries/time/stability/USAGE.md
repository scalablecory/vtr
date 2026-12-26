# stability: how good a clock is, and for how long

A clock that gains exactly one second a day is a fine clock: you know what to subtract.
The trouble is one that gains a second today and loses two tomorrow. So "how good is it"
means "how much does its rate change", and the answer depends on how long you watch: a
crystal beats a GPS receiver from one second to the next, and loses to it over a day.

This library answers it from a list of readings, how far the clock was ahead each second,
while they come in, holes and all, and says how sure the answer is. It tells which of
three clocks is the bad one when none is known to be good, and how long you can do without
the reference.

![Three clocks: the GPS receiver is the worst at one second and the best at seventeen
minutes](examples/stability_three.svg)

## A first program

A crystal oscillator was compared with a GPS receiver once a second for a day. Forty
seconds are missing, and one reading is nonsense. How steady is the crystal?

<!-- example: examples/stability_first.cpp -->
```cpp
// Says how steady a clock is, from how far it was ahead, in nanoseconds, a line each second,
// with "-" where a second is missing.
#include <cstdio>
#include <cstdlib>
#include <vtr/robust/outliers.hpp>
#include <vtr/stability/steadiness.hpp>

using namespace vtr;

int main() {
  static stability::steadiness<10'000> clock({.sample_every = timebase::s(1)});
  static robust::outliers<31> odd({.sigmas = 20, .step = 1});
  for (char line[64]; std::scanf("%63s", line) == 1;) {
    char* end;
    const double ns = std::strtod(line, &end);
    if (end == line || odd.add(ns))
      clock.skip(); // missing, or it cannot be
    else
      clock.add(timebase::ahead(timebase::ns(ns)));
  }

  std::printf("%d of %d seconds missing\n", int(clock.skipped()), int(clock.count()));
  std::puts("over        rate changes by   19 times in 20 from, to");
  for (const auto& over : clock.table()) // 1, 10, 100, ... seconds, as far as it has them
    std::printf("%5.0f s     %.2e          %.2e  %.2e\n", over.span.seconds(), over.deviation,
                over.low, over.high);
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the table"), 1;
}
```

<!-- output: examples/stability_first.out -->
```text
41 of 86400 seconds missing
over        rate changes by   19 times in 20 from, to
    1 s     5.21e-08          5.18e-08  5.25e-08
   10 s     5.19e-09          5.16e-09  5.22e-09
  100 s     5.23e-10          5.19e-10  5.26e-10
 1000 s     1.10e-10          9.49e-11  1.30e-10
10000 s     2.87e-10          1.87e-10  6.07e-10
```

Read a line as: measure the rate over 100 seconds, and over the next 100. The two
typically differ by 1.4 times the number, 7.4e-10 here; times 100 seconds, that is some 74
nanoseconds that you could not have predicted. The number is the (overlapping) Allan
deviation, and a data sheet of an oscillator gives the same. The 1.4, the square root of
2, is a part of its definition.

The first lines fall tenfold each: that is the GPS receiver, whose seconds are 30 ns off
one way or the other. From 1000 seconds to 10000 the number rises: that is the crystal,
whose rate wanders. A record of two clocks shows mostly the worse of the two at each span,
and the lowest point is roughly where to hand over from one to the other.

The two numbers behind it say how sure that is: the true value lies between them 19 times
in 20. We counted it on 120,000 made-up records. The one case below that is a record as
short as 400 readings whose readings jitter: over its shortest span it was 94.5 times in
100, half a point less. A day has only eight and a half times 10,000 seconds, so its last
line is far less certain than the first. The object finds out for that how the clock
wanders. Where the record is too short to tell, it takes the case of which the record says
least, so the range is rather too wide.

`skip()` is a second of which nothing is known. It costs the three differences in each
line that need it, and no other. If you leave the call out instead, all that follows is a
second early. A reading that cannot be is better skipped too: [robust](../robust/USAGE.md)
finds it, or that one reading decides the short lines.

`10'000` is the longest span, in readings. The object keeps twice as many, 160 KB here,
which is why it is `static`. For readings each 10 seconds write
`.sample_every = timebase::s(10)`; the lines are then for 10 s, 100 s and so on. Link
`vtr::stability` and, for the units, `vtr::timebase`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Find out how long you can lose the reference

The antenna cable gets cut. The clock goes on at the rate it had: how far off is it in an
hour? You need not cut anything. A record from a good day has the answer for a loss at
each of its seconds, as long as the clock ran by itself while you compared it. If
something steered it, take the steering out of the record first (`gpsdo::steering_ledger`
of [gpsdo](../gpsdo/USAGE.md) does it), or the answer is far too good: in five simulated
days it said less than 0.1 us for a clock that drifts by 6 to 9 us in four hours.

<!-- example: examples/stability_holdover.cpp#alone -->
```cpp
// Loses the reference at every second of the record. Each time the clock keeps the rate it
// showed over the last hour, and is looked at 1 minute, 10 minutes, 1 hour and 4 hours on.
static stability::left_alone<14'400, 3600> clock(
    {.sample_every = timebase::s(1),
     .after = {timebase::s(60), timebase::s(600), timebase::s(3600), timebase::s(14'400)}});
for (char line[64]; std::scanf("%63s", line) == 1;) {
  char* end;
  const double ns = std::strtod(line, &end);
  if (end == line)
    clock.skip();
  else
    clock.add(timebase::ahead(timebase::ns(ns)));
}
std::puts("alone for   typically off by   at worst   tried");
for (const auto& after : clock.table())
  std::printf("%4.0f min    %8.2f us     %8.2f us   %d times\n", after.span.seconds() / 60,
              after.typical.us(), after.worst.us(), int(after.tried));
```

<!-- output: examples/stability_holdover.out -->
```text
alone for   typically off by   at worst   tried
   1 min        0.12 us         0.44 us   82741 times
  10 min        0.22 us         0.69 us   82201 times
  60 min        0.98 us         2.61 us   79201 times
 240 min        5.54 us        10.15 us   68401 times
```

If 10 us is what your system can stand, this clock lasted nearly four hours at worst. That
is for a day like the one recorded: a room that warms up is not in it unless you recorded
one.

`14'400` and `3600` are the longest time alone and the time in which the clock learns its
rate, both in readings. The times to look at, eight at most, have to be known before the
first reading. A loss is tried only where the hour before it has no hole. The object is
for a `static` too: 1.3 MB here.

## Find the bad one of three clocks

Nothing in the room is better than what you want to test. Then take three, read them with
one counter, all at the same moment, and compare each pair. Each clock appears in two of
the three comparisons, and that is enough to tell them apart.

For spans of your own choice, here three in each decade, there is a layer below: a
`history` in memory that you give it, and an `adev` that reads it. They take whole
numbers, here nanoseconds, and the second argument is the time between two readings in the
same unit.

<!-- example: examples/stability_three.cpp#pair -->
```cpp
constexpr std::array<std::uint64_t, 7> spans{1, 3, 10, 30, 100, 300, 1000};

// Two clocks against each other: the counter's own error is in both, and cancels.
struct pair {
  std::array<stability::history<>::entry, 2048> storage;
  stability::history<> history{storage};
  stability::adev<spans.size()> changes{spans, 1'000'000'000};

  void add(long long a, long long b) {
    history.push(a - b);
    changes.update(history);
  }
  double variance(std::size_t i) const {
    const auto v = changes.variance(i);
    return v ? v->to_double() : 0;
  }
};
```

<!-- example: examples/stability_three.cpp#hat -->
```cpp
static pair ab, ac, bc;
for (long long a, b, c; std::scanf("%lld %lld %lld", &a, &b, &c) == 3;) {
  ab.add(a, b);
  ac.add(a, c);
  bc.add(b, c);
}

curve curves[]{{"GPS receiver", "#257de0", "", 0},
               {"crystal 1", "#f47230", "", 0},
               {"crystal 2", "#00b894", "", 0}};
for (std::size_t i = 0; i < spans.size(); ++i) {
  const double seconds = double(spans[i]);
  const stability::hat each =
      stability::three_cornered_hat(ab.variance(i), ac.variance(i), bc.variance(i));
  curves[0].add(seconds, each.a);
  curves[1].add(seconds, each.b);
  curves[2].add(seconds, each.c);
}
```

The picture above is what it draws, the counter here being worse than all three from 100
seconds on.
Crystal 1 is the one to trust for up to ten minutes, and the receiver after that; crystal
2 is never the best. (`curve` turns a variance into a point: the deviation is its square
root.)

The three have to be independent, and of about the same class: what is left for a very
good clock beside two poor ones is their error. It shows when the variance comes out
negative, which no clock has; `curve::add` leaves such a point out, and crystal 1 has none
at 3 and 10 seconds for that reason. It can as well come out positive and just as wrong.
`n_cornered_hat` takes more clocks than three.

In this layer the size of the storage is a power of two and more than twice the longest
span, and there are no holes. `holdover<4, 2>` of `vtr/stability/holdover.hpp` is in it
too: it lets a clock that is alone keep the change of its rate as well, which helps an
oscillator that ages steadily and hurts one that does not.

## When it goes wrong

**There are fewer lines than you expect.** A line needs a record of more than two of its
spans. Here is the first program on 25 minutes:

<!-- output: examples/stability_odd_days.out -->
```text
0 of 1500 seconds missing
over        rate changes by   19 times in 20 from, to
    1 s     5.26e-08          5.01e-08  5.53e-08
   10 s     5.26e-09          5.00e-09  5.53e-09
  100 s     5.51e-10          3.96e-10  9.00e-10
```

**The short lines are far too high.** Look for one wild reading: `outliers` in the first
program is there for that. A clock that is fast or slow does no harm, however much: only
changes of the rate count.

**A reading counts as missing although you gave one.** `add` does not take a number that
is none, or 53 days or more; `skipped()` counts them.

**The program stops at once.** `sample_every` was zero, or a time in `after` was longer
than the longest time alone. `valid()` of the configuration says it beforehand.

In the layer below a result is a `std::expected`, and `describe(error)` says it in words.
`too_few_samples` goes away with time; `history_too_small` does not, because the storage
must hold more than twice the span; `invalid_m` is a span of zero; `overflow` means that a
sum outgrew 256 bits. A storage whose size is not a power of two stops the program. To
start again, call `history.clear()` and then `reset(history)` of whatever reads it.

## Testing your program

No clock is needed, only one whose answer you can work out:

<!-- example: examples/stability_known.cpp#known -->
```cpp
// How steady a clock is over 1 and 10 seconds that is ahead by `ns(second)` nanoseconds.
auto measure(auto ns) {
  stability::steadiness<10> clock({.sample_every = timebase::s(1)});
  for (int second = 0; second < 1000; ++second)
    clock.add(timebase::ahead(timebase::ns(ns(second))));
  return clock.table();
}

bool measures_right() {
  // A clock that gains 1 us each second is wrong, and as steady as can be.
  const auto fast = measure([](int second) { return 1000.0 * second; });
  // One that is ahead by 0 and 1 ns in turn: the square root of 2 ns in 1 s; nothing in 10 s.
  const auto shaking = measure([](int second) { return double(second % 2); });
  return fast[0].deviation == 0 && fast[1].deviation == 0 && shaking[1].deviation == 0 &&
         std::fabs(shaking[0].deviation - 1.41421356e-9) < 1e-17;
}
```

The comparison of the three zeros with `==` is meant: the sums are whole picoseconds, and
a steady rate leaves nothing of them.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The estimators are compared with an exact independent implementation, and the ranges were
counted. All of these clocks are made up: no record of a real one is in the tests yet.
This project's web server uses the layer below to watch its own clock.
