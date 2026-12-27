# linalg: solve small equations and fit curves, without a heap

Calibrating a sensor, drawing a trend through measurements, finding out what a mixture is
made of: with this library each is one call, and the answer says itself when it is none.
Nothing here takes memory from a heap, so it works without an operating system, too.

It is made for small problems, up to about ten unknowns; a line or a curve can go through
any number of measurements. For more unknowns, or for eigenvalues, take Eigen.

## A first program

<!-- example: examples/linalg_first.cpp -->
```cpp
// Calibrates a kitchen scale. Its sensor gives a number that grows with the weight; five
// known weights tell how to get grams out of it.
#include <cstdio>
#include <vtr/linalg/fit.hpp>

using vtr::linalg::fit_line;
using vtr::linalg::vector;

int main() {
  const vector<5> readings{{84213, 95541, 107094, 129870, 175790}};
  const vector<5> grams{{0, 100, 200, 400, 800}};
  const auto scale = fit_line(readings, grams, {.typical_miss_below = 2}); // grams
  if (!scale)
    return std::puts("a loose wire, or a wrong weight"), 1;
  std::printf("an apple: %.1f g\n", (*scale)(104310));
  std::printf("the scale misses its own five weights by %.1f g\n", scale->typical_miss());

  if (!fit_line({{3999812, 4000247, 3999951, 4000096, 4000283}}, grams, {.typical_miss_below = 2}))
    std::puts("a loose wire: refused");
  if (!fit_line(readings, {{0, 100, 200, 40, 800}}, {.typical_miss_below = 2}))
    std::puts("40 typed for 400: refused");
}
```

<!-- output: examples/linalg_first.out -->
```text
an apple: 176.1 g
the scale misses its own five weights by 0.7 g
a loose wire: refused
40 typed for 400: refused
```

`fit_line` finds, of all straight lines, the one with the smallest sum of squared misses.
The result is an empty `std::optional`, or a line that is called like a function: a
reading goes in, grams come out. `slope()` and `offset()` are there as well.

Through noise there is always a line, too. So say how much it may miss the points:
`typical_miss_below`, in grams here. Without that limit the mistyped 40 would sell the
apple as 115 g. `typical_miss()` is that miss, a kind of average: the squared misses are
added, divided by 3, which is the five points less the line's two numbers, and the root is
taken. It does not say how wrong the apple's weight can be; for that, weigh something else
that you know.

`vector<5>` holds five numbers. Two `std::span<const double>`, of a `std::vector` for
example, are taken as well. Include `<vtr/linalg/fit.hpp>` and link `vtr::linalg`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## More than one input, and a curve

A market stall is cold in the morning and hot at noon, and the scale's sensor feels that.
So its six weights were weighed at six temperatures:

<!-- example: examples/linalg_outdoors.cpp#temperature -->
```cpp
const vector<6> readings{{84213, 94652, 107640, 129450, 176037, 96071}};
const vector<6> celsius{{21, 4, 30, 12, 25, 28}};
const vector<6> grams{{0, 100, 200, 400, 800, 100}};

const auto indoors = fit_line(readings, grams);
const auto anywhere = fit_linear({readings, celsius}, grams, {.typical_miss_below = 2});
```

<!-- example: examples/linalg_outdoors.cpp#use -->
```cpp
std::printf("from the reading alone:     misses by %.1f g\n", indoors->typical_miss());
std::printf("and from the temperature:   misses by %.1f g\n", anywhere->typical_miss());
std::printf("a pear at 4 degrees:        %.1f g\n", (*anywhere)(103340, 4));
std::printf("a warmer degree changes it: %.2f g\n", anywhere->coefficient(1));
```

`fit_linear` takes a list for each input, and its fit is called with a number for each.
`coefficient(1)` belongs to the second input: how much the result changes for a degree.

What rises and falls again is no line. `fit_polynomial<2>` fits a parabola, and
`coefficient(2)` belongs to the square. Here somebody filmed a ball:

<!-- example: examples/linalg_outdoors.cpp#curve -->
```cpp
const vector<5> seconds{{0.0, 0.2, 0.4, 0.6, 0.8}};
const vector<5> meters{{1.52, 2.71, 3.55, 3.92, 3.99}};
if (const auto height = fit_polynomial<2>(seconds, meters, {.typical_miss_below = 0.1}))
  std::printf("gravity from a video:       %.1f m/s2\n", -2 * height->coefficient(2));
```

<!-- output: examples/linalg_outdoors.out -->
```text
from the reading alone:     misses by 5.8 g
and from the temperature:   misses by 0.1 g
a pear at 4 degrees:        176.0 g
a warmer degree changes it: -0.52 g
gravity from a video:       9.7 m/s2
```

All three take `{.through_zero = true}` as well, for what must be 0 at 0, as a fare
without a basic charge.

## Points in a list, and points that count less

When will the disk be full? The points are in `std::vector`s here, any number of them, and
one is not to be trusted:

<!-- example: examples/linalg_disk.cpp#list -->
```cpp
const std::vector<double> day{1, 2, 3, 4, 5, 6, 7};
const std::vector<double> used{402, 405, 411, 460, 418, 420, 425}; // gigabytes
const std::vector<double> weights{1, 1, 1, 0.01, 1, 1, 1};         // day 4: an old backup, too

if (const auto line = fit_line(day, used, weights, {.typical_miss_below = 10}))
  std::printf("%.1f GB a day: 500 are full on day %.0f\n", line->slope(),
              (500 - line->offset()) / line->slope());
```

The third list, before the options, says how much each point counts. An ordinary point has
the weight 1. One of weight 4 counts as four points at that place, one of 0.01 hardly at
all, and one of 0 not at all. `typical_miss()` counts points in the same way: so do not
give all of them small weights, or they add up to too few to say anything.

## Points that come one at a time

A program that runs for months need not keep the points. `line_fitter`,
`polynomial_fitter<2>` and `linear_fitter<2>` take them one by one and hold a few numbers,
less than 200 bytes for a line. `fit()` can be asked at any time:

<!-- example: examples/linalg_disk.cpp#running -->
```cpp
line_fitter growth;
while (const auto now = measure()) {
  growth.add(now->seconds, now->gigabytes);
  if (const auto line = growth.fit())
    std::printf("this time tomorrow: %.0f GB\n", (*line)(now->seconds + 24 * 3600));
}
```

<!-- output: examples/linalg_disk.out -->
```text
3.8 GB a day: 500 are full on day 27
this time tomorrow: 410 GB
this time tomorrow: 413 GB
this time tomorrow: 417 GB
```

The first measurement gives no line yet, so nothing is printed for it. A weight goes into
`add` as its third number, and the options into the fitter: `line_fitter
growth({.typical_miss_below = 2})`.

The points can come from a text, too. In
[examples/linalg_wire.cpp](examples/linalg_wire.cpp) the kitchen scale's weighings arrive
over a serial line, in pieces that are cut anywhere. `weighings` there is a small parser,
of which [`parse`](../parse/USAGE.md)'s guide teaches how to write one; it calls `add` for
each line, and [`charconv`](../charconv/USAGE.md) turns numbers into text and back:

<!-- example: examples/linalg_wire.cpp#together -->
```cpp
vtr::linalg::line_fitter points({.typical_miss_below = 2}); // a few numbers, not the points
const auto add = [&](double reading, double grams) { points.add(reading, grams); };
vtr::parse::feeder<weighings> wire;
while (auto piece = serial.read())
  if (wire.feed(*piece, add) == vtr::parse::status::failed)
    return complain("no weighing");
if (wire.finish(add) != vtr::parse::status::done)
  return complain("the wire closed in the middle of a line");
if (const auto scale = points.fit())
  std::printf("an apple: %s g\n", cc::fixed((*scale)(104310), 1).c_str());
```

<!-- output: examples/linalg_wire.out -->
```text
an apple: 176.1 g
```

## Find amounts that cannot be negative

What is in this granola? Its label and those of the ingredients are four equations. A
matrix has a row for each equation and a column for each unknown, and its size is a part
of its type:

<!-- example: examples/linalg_granola.cpp#label -->
```cpp
constexpr const char* names[] = {"oats", "almonds", "honey", "raisins"};

constexpr matrix<4, 4> in_one_gram{{
    // oats, almonds, honey, raisins
    0.135, 0.21, 0.004, 0.03, // protein
    0.070, 0.50, 0.000, 0.01, // fat
    0.590, 0.09, 0.820, 0.70, // sugar and starch
    0.100, 0.12, 0.000, 0.05, // fibre
}};

constexpr vector<4> label{{11, 9, 60, 7}}; // in 100 g, in whole grams
```

<!-- example: examples/linalg_granola.cpp#solve -->
```cpp
const auto any = vtr::linalg::lstsq(in_one_gram, label);
const auto no_less_than_none = vtr::linalg::nnls(in_one_gram, label);
if (!any.full_rank || !no_less_than_none.full_rank || !no_less_than_none.converged)
  return std::puts("these labels do not tell"), 1;
```

Both give a struct with the answer in `x`: `any.x[0]` are the grams of oats. `lstsq`
stands for least squares. With as many equations as unknowns it solves them; with
more, its answer misses them the least. The label is rounded to whole grams, and that is
enough to send the exact solution far off. `nnls` looks for the best answer without
negative amounts:

<!-- output: examples/linalg_granola.out -->
```text
lstsq:    73 g oats     8 g almonds    42 g honey   -26 g raisins
nnls:     64 g oats     9 g almonds    26 g honey     0 g raisins
```

`full_rank` is false when the equations do not determine the amounts, as when two
ingredients have the same label. `nnls` then gives one of many answers that are as good,
and `lstsq` gives zeros. `converged` is false when `nnls` stopped before it was done.

That 0 is still no proof that there are no raisins. A granola with 5 g of them can have
the same label: rounded so, it says too little to tell honey from raisins, whichever
function you ask.

The number of equations is a part of the type. If it is known only when the program runs,
make the matrix as large as it can get: rows that stay 0 change nothing. Where amounts may
be negative, `fit_linear` with `{.through_zero = true}` takes lists of any length.

All of this can be `constexpr`: then the compiler finds the answer, and the program holds
only the result.

## When it goes wrong

Nothing here throws. A fit is an empty `optional` when

- **the points do not determine it:** a line needs two different places, a parabola three,
  and two inputs must not be the same one in two units;
- **a point is a NaN or infinite**, a weight is below 0, or the result is too large for a
  `double`;
- **it misses the points** by the limit or more. Two points are always met exactly by a
  line, and three by a parabola, which says nothing: `typical_miss()` is infinite then,
  and any limit refuses it.

To say which it was, leave the limit out and look at `typical_miss()` yourself. Infinite
means too few points, or too little weight; too much is noise; and no fit at all is one of
the others.

What you have to look at yourself:

- **Points that barely determine a fit pass.** Two readings a hair apart give a line, and
  a small error in one of them turns it far around. Measure over the whole range that you
  will use.
- **Call the fit; do not calculate with `offset()`**, or with a curve's `coefficient(k)`,
  when all points are far from 0, as times in milliseconds since 1970 are. The offset is
  the value at 0, in 1970, and has few exact digits. The call counts from your first
  point. `lstsq` does not: subtract the first time yourself.
- **Lists of different lengths** end the program with `vtr panic: linalg: a fit's lists
  have different lengths`. Two `vector`s of different sizes do not compile.
- **A `vector<5>` with three numbers compiles.** The other two are 0, and zeros are points
  like any others.
- **`lstsq` and `nnls` give a struct, not an `optional`.** Look at `full_rank` first. It
  is false for a NaN, an infinity or a number above 1e150 as well, and `finite` tells you
  that this was why. Numbers below 1e-150 may count as 0.

## Testing your program

Make up the answer, calculate the measurements from it, and see whether your program finds
it again. Then give it what should be refused: noise, a mistyped number, the same reading
five times. The library's own tests compare it with exact fractions, `lstsq` also with the
columns in every order and with units far apart, and `nnls` with a search through all
combinations.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The methods are the stable ones, tested against exact answers, and vtr's clocks are
steered with them. Not there: how wrong one new answer of a fit can be, which needs a
function that [`fmath`](../fmath/USAGE.md) does not have yet, and numbers in `float`.

There is more in `<vtr/linalg/linalg.hpp>`: `ldlt` and `cholesky` solve equations with a
symmetric positive definite matrix, and `ud` is for Kalman filters.
