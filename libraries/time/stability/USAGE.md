# stability: how good a clock is, and for how long

A clock that gains exactly one second a day is a fine clock: you know what to subtract.
The trouble is one that gains a second today and loses two tomorrow. So "how good is it"
means "how much does its rate change", and the answer depends on how long you watch: a
crystal beats a GPS receiver from one second to the next, and loses to it over a day.

This library answers it from a list of numbers, how far the clock was off each second,
while they come in. It tells which of three clocks is the bad one when none is known to be
good, and how long you can do without the reference.

![Three clocks: the GPS receiver is the worst at one second and the best at seventeen minutes](examples/stability_three.svg)

## A first program

A crystal oscillator was compared with a GPS receiver once a second for a day. How steady
is it?

<!-- example: examples/stability_first.cpp -->
```cpp
// Says how steady a clock is, from how far it was off, in nanoseconds, a line each second.
#include <array>
#include <cstdio>
#include <vtr/stability/streaming.hpp>

namespace stability = vtr::stability;

int main() {
  // The Allan deviation over 1 second to 10000, of samples a second (1e9 ns) apart.
  stability::adev<5> steadiness({1, 10, 100, 1000, 10000}, 1'000'000'000);

  static std::array<stability::history<>::entry, 32768> storage;
  stability::history<> history(storage);
  for (long long off; std::scanf("%lld", &off) == 1;) {
    history.push(off);
    steadiness.update(history);
  }

  std::puts("over        rate changes by");
  for (std::size_t i = 0; i < 5; ++i) {
    std::printf("%5d s     ", int(steadiness.m(i)));
    if (const auto change = steadiness.deviation(i))
      std::printf("%.1e\n", *change);
    else
      std::puts("(too few samples)");
  }
}
```

<!-- output: examples/stability_first.out -->
```text
over        rate changes by
    1 s     5.2e-08
   10 s     5.2e-09
  100 s     5.2e-10
 1000 s     1.1e-10
10000 s     2.9e-10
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

For readings each 10 seconds, write `10'000'000'000` for the second argument, their
distance in nanoseconds. The spans count readings, not seconds: 1 is then 10 seconds, and
an hour is 360. `storage` is the past that the estimator looks back on: a power of two,
and more than twice the longest span. Each entry is 8 bytes. The sums are integers, so a
long run adds no rounding, but whole nanoseconds are a jitter of their own: for a very
good clock count in picoseconds, with `1'000'000'000'000` as the second argument. Link
`vtr::stability`.

A day has only eight and a half times 10,000 seconds, so the last line is much less
certain than the first. `vtr/stability/confidence.hpp` says how much:
`edf_avar(86400, 10000, -2)` is what the readings are worth there (2 stands for readings
that jitter, -2 for a rate that wanders; 1, 0 and -1 lie between), and
`chi2_interval(variance, that, 0.05)` gives the bounds of the variance that hold 19 times
in 20. For the last line the true number is between 0.65 and 2.2 times the one printed.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Find the bad one of three clocks

Nothing in the room is better than what you want to test. Then take three, read them with
one counter, all at the same moment, and compare each pair. Each clock appears in two of
the three comparisons, and that is enough to tell them apart.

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

## Find out how long you can lose the reference

The antenna cable gets cut. The clock goes on at the rate it had: how far off is it in an
hour? You need not cut anything. A record from a good day has the answer for a loss at
each of its seconds, as long as the clock ran by itself while you compared it. If
something steered it, take the steering out of the record first (`gpsdo::steering_ledger`
of [gpsdo](../gpsdo/USAGE.md) does it), or the answer is far too good: in five simulated
days it said less than 0.1 us for a clock that drifts by 6 to 9 us in four hours.

<!-- example: examples/stability_holdover.cpp#holdover -->
```cpp
// Loses the reference at every second of the record. Each time the clock keeps the rate it
// showed over the last hour, and is looked at 1 minute, 10 minutes, 1 hour and 4 hours on.
stability::holdover<4> loss(3600, {60, 600, 3600, 14400});

using history = stability::history<loss.moments>;
static std::array<history::entry, 32768> storage;
history recent(storage);
for (long long off; std::scanf("%lld", &off) == 1;) {
  recent.push(off);
  loss.update(recent);
}
```

<!-- example: examples/stability_holdover.cpp#result -->
```cpp
const auto mean_square = loss.mean_square(i);
const auto worst = loss.worst(i);
if (mean_square && worst)
  std::printf("%4d min    %8.2f us     %8.2f us   %d times\n", int(loss.horizon(i) / 60),
              mean_square->sqrt_to_double() / 1000, worst->to_double() / 1000,
              int(loss.trials(i)));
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
one. `holdover<4, 2>` lets the clock keep the change of its rate as well, which helps an
oscillator that ages steadily and hurts one that does not: try both on your record. The
history has to hold the hour, the longest time alone and one more sample, again as a power
of two.

## When it goes wrong

A result is a `std::expected`, because at first there is none. Here is the first program
on a record of 25 minutes, and on the full day with one reading 50 us wrong:

<!-- output: examples/stability_odd_days.out -->
```text
short:
over        rate changes by
    1 s     5.3e-08
   10 s     5.3e-09
  100 s     5.5e-10
 1000 s     (too few samples)
10000 s     (too few samples)
glitch:
over        rate changes by
    1 s     3.0e-07
   10 s     3.0e-08
  100 s     3.0e-09
 1000 s     3.2e-10
10000 s     2.9e-10
```

The error says which it is: `too_few_samples` goes away with time; `history_too_small`
does not, because `storage` must hold more than twice the span (a `holdover` says
`too_few_samples` for both, so compare `storage.size()` with its `span()`); `invalid_m` is
a span of zero; `overflow` means that a sum outgrew 256 bits. `describe(error)` says it in
words, for a message. A `storage` whose size is not a power of two stops the program at
once.

One wild reading in 86,400 made this clock look six times worse at the short spans. The
library believes what you push, so throw out first what cannot be; `vtr::robust` helps.
And push one value for each second: a missing one moves all that follow. Fill the gap, or
start again: `history.clear()`, then `steadiness.reset(history)`. A `holdover` has
no `reset`: make a new one.

## Testing your program

No clock is needed, only one whose answer you can work out:

<!-- example: examples/stability_known.cpp#known -->
```cpp
// The Allan variance over 1 and 2 seconds of a clock that is off by `off(second)` ns.
std::array<double, 2> measure(auto off) {
  std::array<stability::history<>::entry, 8> storage;
  stability::history<> history(storage);
  stability::adev<2> changes({1, 2}, 1'000'000'000);
  for (std::int64_t second = 0; second < 1000; ++second) {
    history.push(off(second));
    changes.update(history);
  }
  return {changes.variance(0)->to_double(), changes.variance(1)->to_double()};
}

int main() {
  // A clock that gains 1 us each second is wrong, and as steady as can be.
  const auto fast = measure([](std::int64_t second) { return 1000 * second; });
  // One that is off by 0 and 1 ns in turn: 2 ns squared, over 2, at 1 s; nothing at 2 s.
  const auto shaking = measure([](std::int64_t second) { return second % 2; });

  const bool right = fast[0] == 0 && fast[1] == 0 && shaking[0] == 2e-18 && shaking[1] == 0;
  std::puts(right ? "measured right" : "measured wrong");
}
```

The comparison with `==` is meant: the variance is an exact fraction, and `to_double()`
rounds it once.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The arithmetic is as good as it gets: the estimators are compared with an exact
independent implementation. This project's web server uses it to watch its own clock. What
is missing is around it: the setup of an estimator, and a plain way to say how sure a
number is, without knowing the kind of the noise by its number.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `static std::array<stability::history<>::entry, 32768> storage;` breaks 1: a size that
  the reader works out from the spans, rounds up to a power of two, and gets wrong at
  first. Wanted: `stability::record<adev<5>>`, which knows what it needs.
- `stability::adev<5> steadiness({1, 10, 100, 1000, 10000}, 1'000'000'000);` breaks 2: the
  last number is a second in the samples' unit, and nothing says so. Wanted: a unit type,
  or `{.sample_every = 1s}`.
- `using history = stability::history<loss.moments>;` breaks 1: how the holdover keeps its
  sums is the library's business. Wanted: no such line.
- "A `holdover` does not say that its history is too small" breaks 3: it answers
  `too_few_samples` for ever, and it cannot be reset. Wanted: `history_too_small` and
  `loss.reset(record)`.
- "gaps in the data (a missing sample must be filled by the caller or the record split)"
  breaks 4: real records have holes. Wanted: `history.skip()`.
- Held by the release check: `tests/confidence_test.cpp`.
- Held by the release check: `tests/total_edf_test.cpp`.
- Held by the release check: `tests/windowed_test.cpp`.
