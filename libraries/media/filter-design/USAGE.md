# filter-design: from "less mud" to the numbers a filter runs on

You know what you want to hear: less rumble, more of the voice, that whistle gone. A
filter wants five numbers. This library works them out, from a pitch, a width and a
number of decibels, or from a textbook's formula, or from the parts of a circuit. If you
have a sound and want it changed, [`audio`](../audio/USAGE.md) does both steps at once;
this is for a sensor, a motor, a curve on a screen, or a loop of your own.

![An equalizer curve: down at 100 Hz and 350 Hz, up at 3500
Hz](examples/design_picture.svg)

**In Python, look at [SciPy](https://docs.scipy.org/doc/scipy/reference/signal.html)
first:** its `signal` module designs far more kinds, and draws them. What it cannot do is
work inside your program. These functions do, when a knob turns or a sensor reports
another rate, on a board without an operating system too: no allocation, nothing thrown.

## A first program

The equalizer above, for a dull recording of a voice.

<!-- example: examples/design_first.cpp -->
```cpp
// An equalizer for a dull recording of a voice, and what it does at each pitch.
#include <array>
#include <cstdio>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>

namespace design = vtr::filter_design;

int main() {
  const double rate = 48000; // samples a second
  const auto rumble = design::peaking(rate, {.hz = 100, .q = 0.7, .db = -6});
  const auto mud = design::peaking(rate, {.hz = 350, .q = 1.2, .db = -4});
  const auto consonants = design::peaking(rate, {.hz = 3500, .q = 0.9, .db = 5});
  if (!rumble || !mud || !consonants) {
    std::puts("a filter that this sample rate cannot have");
    return 1;
  }

  const std::array equalizer{*rumble, *mud, *consonants};
  for (const double hz : {50, 100, 200, 350, 700, 1400, 3500, 7000, 14000})
    std::printf("%5.0f Hz %+5.1f dB\n", hz, design::response_db(equalizer, rate, hz));
}
```

<!-- output: examples/design_first.out -->
```text
   50 Hz  -2.9 dB
  100 Hz  -6.3 dB
  200 Hz  -4.2 dB
  350 Hz  -5.0 dB
  700 Hz  -1.0 dB
 1400 Hz  +0.8 dB
 3500 Hz  +5.0 dB
 7000 Hz  +1.6 dB
14000 Hz  +0.2 dB
```

`hz` is the pitch in the middle, `db` how much louder it gets there, and `q` how narrow
the band is, the pitch divided by the width: at 0.7 it is about two octaves wide, at 1.4
one. Each call returns a `std::expected`: a `section`, which holds the five numbers, or an
`error`. `response_db` says what sections in a row do to a pitch. Link
`vtr::filter-design`.

To run them over any row of numbers, give the sections to
[`signal-filter`](../signal-filter/USAGE.md). A knob that turns needs new sections, not a
new library: work them out again when it has moved, not for each sample.

(`examples/design_picture.cpp` draws the picture; the dashed lines are the three bands.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Cut the lows, the highs or one whistle

The filters that people ask for by name, in `<vtr/filter_design/named.hpp>`. `design` is
short for `vtr::filter_design`.

<!-- example: examples/design_cut.cpp#shapes -->
```cpp
const auto low = design::low_pass(rate, {.hz = 1000});
const auto high = design::high_pass(rate, {.hz = 1000});
const auto whistle = design::notch(rate, {.hz = 1000, .q = 10});
const auto band = design::band_pass(rate, {.hz = 1000, .q = 2});
const auto bright = design::high_shelf(rate, {.hz = 1000, .db = 6});
const auto steep = design::butterworth_low_pass<4>(rate, 1000); // two sections
```

All six at 1 kHz, in dB; at -100 there is nothing left.

<!-- output: examples/design_cut.out -->
```text
             low    high   notch    band   shelf   steep
  125 Hz       0     -36       0     -24       0       0
  250 Hz       0     -24       0     -18       0       0
  500 Hz       0     -12       0     -10       0       0
  900 Hz      -2      -4      -1      -1       2      -2
 1000 Hz      -3      -3    -100       0       3      -3
 1100 Hz      -4      -2      -1      -1       4      -5
 2000 Hz     -12       0       0     -10       6     -24
 4000 Hz     -24       0       0     -18       6     -49
 8000 Hz     -38       0       0     -25       6     -76
```

There is a `low_shelf` too, which changes what is below the pitch. Without a `q`, the
low-pass and the high-pass are the flattest there are (Butterworth). A steeper one is
several sections in a row: `butterworth_low_pass<4>` falls by 24 dB for each octave,
`<8>` by 48. A narrower notch takes less with it, and needs longer until the whistle is
gone. With these an equalizer is three lines and its curve a fourth:

<!-- example: examples/design_equalizer.cpp -->
```cpp
// An equalizer of three filters that people ask for by name, and its curve.
#include <array>
#include <cstdio>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>

namespace design = vtr::filter_design;

int main() {
  const double rate = 48000;
  const auto rumble = design::high_pass(rate, {.hz = 40});
  const auto warmth = design::low_shelf(rate, {.hz = 200, .db = 4});
  const auto boom = design::peaking(rate, {.hz = 100, .q = 2, .db = -6});
  if (!rumble || !warmth || !boom) {
    std::puts("a filter that this sample rate cannot have");
    return 1;
  }
  const std::array equalizer{*rumble, *warmth, *boom};
  for (const double hz : {20, 40, 60, 100, 200, 400})
    std::printf("%4.0f Hz %5.1f dB\n", hz, design::response_db(equalizer, rate, hz));
}
```

<!-- output: examples/design_equalizer.out -->
```text
  20 Hz  -8.4 dB
  40 Hz   0.6 dB
  60 Hz   2.1 dB
 100 Hz  -2.4 dB
 200 Hz   1.4 dB
 400 Hz   0.1 dB
```

The pitch that you name is exact at each sample rate. Near half of the rate the curves get
narrower than a circuit's, since there is nothing beyond.

## Copy a circuit

A loudspeaker sends the high notes to its tweeter through two capacitors and a coil. This
gives the same filter from the parts list. `bilinear` takes a filter as textbooks have it,
a fraction of two polynomials in `s`, the constant first. Three such parts make a
polynomial of the third degree, and a section has room for two: `factor_cubic` splits it.

<!-- example: examples/design_circuit.cpp#circuit -->
```cpp
// A capacitor in series, a coil across, another capacitor in series, then the tweeter:
//   H(s) = w s^3 / (1 + u s + v s^2 + w s^3)
std::expected<crossover, design::error> tweeter(double rate, double c1, double coil, double c2,
                                                double ohms) {
  const double u = c2 * ohms, v = coil * (c1 + c2), w = coil * c1 * c2 * ohms;
  const auto parts = design::factor_cubic(u, v, w); // (1 + first s)(1 + linear s + quadratic s^2)
  if (!parts)
    return std::unexpected(parts.error());
  const auto first = design::bilinear({0, parts->first, 0}, {1, parts->first, 0}, rate, true);
  const auto second =
      design::bilinear({0, 0, parts->quadratic}, {1, parts->linear, parts->quadratic}, rate);
  if (!first || !second)
    return std::unexpected(design::error::unrepresentable);
  return crossover{*first, *second};
}
```

What the tweeter hears through 4.4 uF, 0.32 mH and 13.3 uF, at 8 ohms, by the laws of
circuits and by the copy:

<!-- output: examples/design_circuit.out -->
```text
         circuit   copy
  375 Hz   -54.2  -54.2 dB
  750 Hz   -36.1  -36.1 dB
 1500 Hz   -18.1  -18.1 dB
 3000 Hz    -3.0   -3.0 dB
 6000 Hz    -0.1   -0.1 dB
12000 Hz    -0.0   -0.0 dB
```

`factor_cubic` returns its three numbers in a struct, or an `error`. It wants `u`, `v` and
`w` above 0, and `u * v` above `w`, as these parts give whatever their values. The `true`
says that a section is of the first degree.

Near half the sample rate a copy falls away from its circuit; here 96000 samples a second
keep the two together. At a lower rate, say which pitch must be right:
`design::bilinear(over, under, rate, design::keep{3000})`, and there the two are the same.

## When it goes wrong

`invalid_parameter` is a question without an answer: a pitch at or above half the samples
a second, a `q` of 0, more than 120 dB. `unrepresentable` is one whose answer is no usable
filter: it would grow louder without end, or its numbers do not fit a `double`. `describe`
says it in words:

<!-- example: examples/design_refused.cpp#mistakes -->
```cpp
show("5 kHz at 48000 samples a second", design::peaking(48000, 5000, 1, 3));
show("5 kHz at 8000 samples a second", design::peaking(8000, 5000, 1, 3));
show("a circuit that oscillates", design::bilinear({1, 0, 0}, {1, -1e-3, 1e-6}, 48000));
```

<!-- output: examples/design_refused.out -->
```text
5 kHz at 48000 samples a second:
  fine
5 kHz at 8000 samples a second:
  a setting of the filter is out of its range: is its frequency below half the sample rate?
a circuit that oscillates:
  no usable filter comes out: it would grow louder without end, or it is too extreme
```

A section that you do get is stable. That holds for one that stays as it is; changing it
while a signal runs through is [another
matter](../signal-filter/USAGE.md#change-the-filter-while-it-runs).

## Testing your program

Ask `response_db` where it matters: in the middle of a `peaking` band it is the decibels
you asked for, far from it 0. That needs no sound and no ear. The numbers can differ in
the last digits between compilers and machines, so compare with a tolerance.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The named filters are tested against the analog filters they stand for, from 8000 to
192000 samples a second. Chebyshev and elliptic filters, and those that keep the phase, are
not in it.

- Held by the release check: `tests/test.cpp`.
