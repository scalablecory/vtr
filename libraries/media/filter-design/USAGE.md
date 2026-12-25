# filter-design: from "less mud" to the numbers a filter runs on

You know what you want to hear: less rumble, more of the voice, that whistle gone. A
filter wants five numbers. This library works them out, from a pitch, a width and a
number of decibels, or from a textbook's formula, or from the parts of a circuit.

![An equalizer curve: down at 100 Hz and 350 Hz, up at 3500
Hz](examples/design_picture.svg)

## A first program

The equalizer above, for a dull recording of a voice.

<!-- example: examples/design_first.cpp -->
```cpp
// An equalizer for a dull recording of a voice, and what it does at each pitch.
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>
#include <vtr/filter_design/design.hpp>

using namespace vtr::filter_design;

// How much louder a section makes a tone of `hz`, in dB.
double response(const section& s, double rate, double hz) {
  const auto z = std::polar(1.0, -2 * std::numbers::pi * hz / rate);
  return 20 * std::log10(std::abs((s.b0 + z * (s.b1 + z * s.b2)) / (1.0 + z * (s.a1 + z * s.a2))));
}

int main() {
  const double rate = 48000; // samples a second
  const std::array bands{
      peaking(rate, 100, 0.7, -6), // less rumble: 6 dB down at 100 Hz, over a wide band
      peaking(rate, 350, 1.2, -4), // less mud
      peaking(rate, 3500, 0.9, 5), // more consonants
  };

  for (const double hz : {50, 100, 200, 350, 700, 1400, 3500, 7000, 14000}) {
    double db = 0;
    for (const auto& band : bands) {
      if (!band)
        return 1;
      db += response(*band, rate, hz);
    }
    std::printf("%5.0f Hz %+5.1f dB\n", hz, db);
  }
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

`peaking` takes the samples a second, the pitch in the middle, how narrow the band is, and
the decibels there. How narrow is Q, the pitch divided by the width: at 0.7 the band is
about two octaves wide, at 1.4 one. It returns a `std::expected`: a `section`, which holds
the five numbers, or an `error`. `response` belongs to this program: it asks a section
what it does to a tone, and `#include <complex>` does the work. Link `vtr::filter-design`.

To hear it, give the sections to [`audio-process`](../audio-process/USAGE.md), which runs
them over a sound, or to [`signal-filter`](../signal-filter/USAGE.md), which runs one over
any row of numbers. A knob that turns needs new sections, not a new library: work them out
again when it has moved, not for each sample.

(`examples/design_picture.cpp` draws the picture; the dashed lines are the three bands.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Cut the lows, the highs or one whistle

For these three you write the formula, and `bilinear` makes the section: it takes a filter
as textbooks have it, a fraction of two polynomials in `s`, the constant first. `design`
is short for `vtr::filter_design`.

<!-- example: examples/design_cut.cpp#shapes -->
```cpp
using result = std::expected<design::section, design::error>;

// `hz` as the textbook's w, bent so that it comes out of `bilinear` in the right place.
double corner(double rate, double hz) { return 2 * rate * std::tan(std::numbers::pi * hz / rate); }

// Butterworth, 12 dB an octave: 1 / (1 + 1.41 s/w + (s/w)^2), and (s/w)^2 over the same.
result low_pass(double rate, double hz) {
  const double w = corner(rate, hz);
  return design::bilinear({1, 0, 0}, {1, std::numbers::sqrt2 / w, 1 / (w * w)}, rate);
}
result high_pass(double rate, double hz) {
  const double w = corner(rate, hz);
  return design::bilinear({0, 0, 1 / (w * w)}, {1, std::numbers::sqrt2 / w, 1 / (w * w)}, rate);
}
// Takes out `hz` and little else; the larger `q`, the less.
result notch(double rate, double hz, double q) {
  const double w = corner(rate, hz);
  return design::bilinear({1, 0, 1 / (w * w)}, {1, 1 / (q * w), 1 / (w * w)}, rate);
}
```

The three at 1 kHz, in dB; at -100 there is nothing left. The last column is a fourth,
which keeps one band and has a function: `design::normalized_bandpass(rate, hz, q)`, in
`<vtr/filter_design/bands.hpp>`.

<!-- output: examples/design_cut.out -->
```text
            low    high   notch    band
  125 Hz      0     -36       0     -24
  250 Hz      0     -24       0     -18
  500 Hz      0     -12       0     -10
  900 Hz     -2      -4      -1      -1
 1000 Hz     -3      -3    -100       0
 1100 Hz     -4      -2      -1      -1
 2000 Hz    -12       0       0     -10
 4000 Hz    -24       0       0     -18
 8000 Hz    -38       0       0     -25
```

A steeper cut is several of these in a row, and their decibels add up. For the well-known
one that falls twice as fast (Butterworth, 24 dB an octave), run two low-passes, or two
high-passes: the first with 1.848 where `sqrt2` stands, the second with 0.765.

## Copy a circuit

A loudspeaker sends the high notes to its tweeter through two capacitors and a coil. This
gives the same filter from the parts list. Three such parts make a polynomial of the third
degree, and a section has room for two: `factor_cubic` splits it.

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
says that a section is of the first degree. Near half the sample rate a copy falls away
from its circuit; here 96000 samples a second keep the two together, and `corner`, above,
would move one pitch into place.

## When it goes wrong

`invalid_parameter` is a question without an answer: a pitch at or above half the samples
a second, a Q of 0, more than 120 dB. `unrepresentable` is one whose answer is no usable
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
while sound runs through is [another
matter](../signal-filter/USAGE.md#change-the-filter-while-it-runs).

## Testing your program

Ask for the response where it matters, as `response` does: in the middle of one `peaking`
band it is the decibels you asked for, far from it 0. That needs no sound and no ear. The
numbers can differ in the last digits between compilers and machines, so compare with a
tolerance.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

What it designs is right, and what it cannot design it says. But of the filters that an
equalizer or a sensor asks for, two have a function.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `return design::bilinear({1, 0, 0}, {1, std::numbers::sqrt2 / w, 1 / (w * w)}, rate);`
  breaks 4: a low-pass is the first filter that people want, and here it is a page of a
  textbook. Wanted: `low_pass(rate, 1000)`, and the high-pass, the notch and the shelves.
- `return 2 * rate * std::tan(std::numbers::pi * hz / rate);` breaks 1: forget it, and the
  filter sits at another pitch, with no error. Wanted: `bilinear` told the pitch to keep.
- `return 20 * std::log10(std::abs((s.b0 + z * (s.b1 + z * s.b2)) / (1.0 + z * (s.a1 + z * s.a2))));`
  breaks 4: who designs a filter wants to see what it does. Wanted:
  `response_db(section, rate, hz)`.
- `peaking(rate, 100, 0.7, -6), // less rumble: 6 dB down at 100 Hz, over a wide band`
  breaks 2: four numbers in a row, and which is which is to be learned by heart. Wanted:
  `peaking(rate, {.hz = 100, .q = 0.7, .db = -6})`.
- Held by the release check: `tests/test.cpp`.
