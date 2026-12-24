# linalg: fit a line on a chip that has no memory to spare

Calibrating a sensor, drawing a trend through measurements, finding out what a mixture is
made of: all three are a handful of equations, and a dozen lines with this library. The
numbers of rows and columns are part of the types. So there is no heap, no way to run out
of memory while calculating, and a matrix of the wrong shape does not compile. All of it
is one header, and works without an operating system.

It is made for small problems, up to about ten unknowns. For larger ones, for sizes that
you know only when the program runs, or for eigenvalues, take Eigen.

## A first program

<!-- example: examples/linalg_first.cpp -->
```cpp
// Calibrates a kitchen scale. Its sensor gives a number that grows with the weight; five
// known weights tell how to get grams out of it.
#include <cstdio>
#include <optional>
#include <vtr/linalg/linalg.hpp>

using vtr::linalg::matrix;
using vtr::linalg::vector;

struct calibration {
  double per_step, offset;
  double grams(double reading) const { return per_step * reading + offset; }
};

// Two unknowns and five measurements: the line that misses the measurements the least.
// Nothing if there is no such line, or if it misses them by 2 g and more.
std::optional<calibration> calibrate(const vector<5>& readings, const vector<5>& grams) {
  matrix<5, 2> measured;
  for (std::size_t i = 0; i < 5; ++i) {
    measured(i, 0) = readings[i];
    measured(i, 1) = 1;
  }
  const auto fit = vtr::linalg::lstsq(measured, grams);
  if (!fit.full_rank || fit.residual_norm2 > 5 * (2 * 2))
    return std::nullopt;
  return calibration{fit.x[0], fit.x[1]};
}

int main() {
  const vector<5> readings{{84213, 95541, 107094, 129870, 175790}};
  const vector<5> grams{{0, 100, 200, 400, 800}};
  if (const auto scale = calibrate(readings, grams)) {
    for (std::size_t i = 0; i < 5; ++i)
      std::printf("%3.0f g is shown as %5.1f g\n", grams[i], scale->grams(readings[i]));
    std::printf("an apple: %.1f g\n", scale->grams(104310));
  }
  if (!calibrate({{3999812, 4000247, 3999951, 4000096, 4000283}}, grams))
    std::puts("a loose wire: refused");
  if (!calibrate(readings, {{0, 100, 200, 40, 800}}))
    std::puts("40 typed for 400: refused");
}
```

<!-- output: examples/linalg_first.out -->
```text
  0 g is shown as   0.5 g
100 g is shown as  99.5 g
200 g is shown as 200.4 g
400 g is shown as 399.3 g
800 g is shown as 800.3 g
an apple: 176.1 g
a loose wire: refused
40 typed for 400: refused
```

`lstsq` stands for least squares: of all lines, it finds the one with the smallest sum of
squared misses, and `fit.residual_norm2` is that sum. Each row of the matrix is a
measurement, each column belongs to an unknown. The column of ones is there for the
offset. For a curve, use a `matrix<5, 3>` with one more column for the square of the
reading; `fit.x` has the unknowns in the order of the columns. As many rows as unknowns
work too: then it solves the equations. Link `vtr::linalg`.

`full_rank` is false when the readings are all the same. A loose wire gives noise instead,
and through noise there is always a line. So look at how far the line misses, too: without
that test the mistyped 40 would sell the apple as 115 g.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Find amounts that cannot be negative

What is in this granola? Its label and those of the ingredients are four equations:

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
```

The label is rounded to whole grams, and that is enough to send the exact solution far
off. `nnls` looks for the best answer without negative amounts:

<!-- output: examples/linalg_granola.out -->
```text
lstsq:    73 g oats     8 g almonds    42 g honey   -26 g raisins
nnls:     64 g oats     9 g almonds    26 g honey     0 g raisins
```

That 0 is no proof that there are no raisins. A granola with 5 g of them can have the same
label: it says too little to tell honey from raisins, whichever function you ask.

Both kinds of matrix can be `constexpr`, and so can the solution: then the compiler finds
it, and the program holds only the result.

## When it goes wrong

Nothing here throws. Look at what each answer says of itself, and at your data before:

- **`full_rank` is false** when the measurements do not determine the unknowns, as when
  all readings are the same. `x` is zero then, not a guess.
- **Measurements that barely determine them pass.** Two readings a hair apart give a line,
  and a small error in one of them turns it far around. Measure over the whole range that
  you will use.
- **Large numbers that lie close together cost digits**, as times in milliseconds since
  1970 do. Subtract the first one from each before you fit.
- **A NaN, an infinity or a number above 1e150** makes `finite` false, and with it
  `full_rank`, or `converged` of `nnls`. So one test finds a sensor that sent nonsense,
  too.
- **`nnls` has no `full_rank`.** With fewer equations than unknowns it gives one of
  endlessly many answers, and nothing says so. `converged` is false only when it stopped
  before it was done.
- **A list that is too short compiles.** In a `vector<5>` with three numbers the other two
  are 0, and zeros are measurements like any others. A list that is too long does not
  compile.

## Testing your program

Make up the answer, calculate the measurements from it, and see whether your function
finds it again; `calibrate` above takes and returns plain numbers. Then give it what
should be refused: noise, a mistyped number, the same reading five times. The library's
own tests compare it with exact fractions, in every order of the columns and with their
units far apart, and `nnls` with a search through all combinations as well.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The methods are the stable ones, tested against exact answers, and vtr's clocks are
steered with them. A fit takes more lines than it should, and whether the answer is good
is left to you.

There is more in the header: `ldlt` and `cholesky` solve equations with a symmetric
positive definite matrix, and `ud` is for Kalman filters.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `measured(i, 1) = 1;` breaks 1: filling a matrix hides that this is a straight line.
  Wanted: `fit_line(readings, grams)`, and `fit_polynomial<2>` for a curve.
- `if (!fit.full_rank || fit.residual_norm2 > 5 * (2 * 2))` breaks 2: when you forget
  this line, zeros or nonsense look like a result, and the limit is a sum of squares.
  Wanted: a `std::optional`, and a `typical_miss()` in the unit of the measurements.
- "`converged` does not mean that there is one answer." breaks 2: one of endlessly many
  looks like the only one. Wanted: a `full_rank` in the result of `nnls`, too.
