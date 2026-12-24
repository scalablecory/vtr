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
std::optional<calibration> calibrate(const vector<5>& readings, const vector<5>& grams) {
  matrix<5, 2> measured;
  for (std::size_t i = 0; i < 5; ++i) {
    measured(i, 0) = readings[i];
    measured(i, 1) = 1;
  }
  const auto fit = vtr::linalg::lstsq(measured, grams);
  if (!fit.full_rank)
    return std::nullopt; // the readings are all the same: is the sensor connected?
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
  if (!calibrate({{8388607, 8388607, 8388607, 8388607, 8388607}}, grams))
    std::puts("no wire: this cannot be calibrated");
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
no wire: this cannot be calibrated
```

`lstsq` stands for least squares: of all lines, it finds the one with the smallest sum of
squared misses, and `fit.residual_norm2` is that sum. Each row of the matrix is a
measurement, each column belongs to an unknown. The column of ones is there for the
offset. For a curve, use a `matrix<5, 3>` with one more column for the square of the
reading; `fit.x` has the unknowns in the order of the columns. As many rows as unknowns
work too: then it solves the equations. Link `vtr::linalg`.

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

Both kinds of matrix can be `constexpr`, and so can the solution: then the compiler finds
it, and the program holds only the result.

## When it goes wrong

Nothing here throws. Look at what each answer says of itself, and at your data before:

- **`full_rank` is false** when the measurements do not determine the unknowns, as with
  the loose wire above. `x` is zero then, not a guess.
- **Measurements that barely determine them pass.** Two readings a hair apart give a line,
  and a small error in one of them turns it far around. Measure over the whole range that
  you will use.
- **`full_rank` is also false when one column is 1,000,000,000,000 times as large as
  another.** Next to a column of ones, times in milliseconds since 1970 are too large, and
  so are the squares of readings around a million. Subtract the first reading from each:
  that also makes the result more exact.
- **A NaN in the second argument** of `lstsq` gives a NaN in `x`, with `full_rank` true;
  one in the matrix makes `full_rank` false. `nnls` gives zeros for both. Check what a
  sensor sends before you calculate with it.
- **`converged` of `nnls` can be false for a right answer**, when the data fit exactly.
  Judge by `residual_norm2`, which is the sum of the squared misses here too.

## Testing your program

Make up the answer, calculate the measurements from it, and see whether your function
finds it again; `calibrate` above takes and returns plain numbers. The library's own tests
solve thousands of random problems, and compare `nnls` with a search through all
combinations.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The methods are the stable ones, tested on random problems, and vtr's clocks are steered
with them. A fit takes more lines than it should. `full_rank` lets a NaN pass, and
`converged` says true for one and sometimes false for a right answer.

There is more in the header: `ldlt` and `cholesky` solve equations with a symmetric
positive definite matrix, and `ud` is for Kalman filters.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `measured(i, 1) = 1;` breaks 1: filling a matrix hides that this is a straight line.
  Wanted: `fit_line(readings, grams)`, and `fit_polynomial<2>` for a curve.
- `if (!fit.full_rank)` breaks 2: when you forget this line, zeros look like a result.
  Wanted: a `std::optional`, which is empty then.
- "Columns of very different size count as dependent." breaks 2: a good set of
  measurements is refused because of its units. Wanted: columns that `lstsq` scales
  itself.
- "`converged` says little." breaks 2: true for a NaN, and sometimes false for the right
  answer. Wanted: false for a NaN, and true whenever nothing better exists.
