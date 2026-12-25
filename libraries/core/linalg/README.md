# linalg

Status: experimental (0.1.0). Decision 0032.

Names: target `vtr::linalg`, include `<vtr/linalg/...>`, namespace `vtr::linalg`.

Fixed-size dense linear algebra in double precision for clock estimators and small fits.
Every dimension is a template parameter; nothing allocates. [USAGE.md](USAGE.md) shows it
in use.

- `matrix<R, C>`, `vector<N>`: row-major value types with `+ - *`, scalar products,
  `transpose`, `dot`, `outer`, `identity`, `diagonal`, `symmetrize`.
- `ldlt<N>`: A = L D L^T without square roots; `solve` (any number of right-hand sides),
  `log_det`. The normal equations and covariance-weighted combinations.
- `cholesky<N>`: A = L L^T; `solve`, `solve_lower` (whitening).
- `ud<N>`: P = U D U^T, U unit upper triangular; the factored covariance of the
  Bierman-Thornton Kalman filter (`estimation`). `factor`, `compose`.
- `lstsq<M, N>`: least squares by Householder QR with a rank check that no column's unit
  changes; the condition number is not squared, so polynomial fits in raw time units keep
  their accuracy.
- `nnls<M, N>`: non-negative least squares (Lawson and Hanson's active-set method), for
  fitting noise coefficients that cannot be negative.
- `fit_line`, `fit_polynomial<Degree>`, `fit_linear`: the best line, curve or mixture of
  inputs as an optional that is called like a function, with a limit for how far it may
  miss its points, weights, and fits through zero.
- `line_fitter`, `polynomial_fitter<Degree>`, `linear_fitter<Inputs>`: the same from
  points that come one at a time, by Givens rotations into a triangle.

API: `vtr/linalg/linalg.hpp`, `vtr/linalg/fit.hpp`.

Factorizations return `false` for a matrix that is not positive definite, and `lstsq` a
`full_rank` of `false` for columns that depend on each other, so a covariance that lost
definiteness is visible to the estimator. A NaN in a matrix is refused the same way, and
`lstsq` and `nnls` say `finite` false for one in their data. A NaN in the right-hand side
of a factorization's `solve` comes out in the answer.

Examples: `examples/linalg_first.cpp` (a scale calibrated with five weights),
`examples/linalg_outdoors.cpp` (a second input, and a parabola),
`examples/linalg_disk.cpp` (weights, and points that come one at a time),
`examples/linalg_wire.cpp` (weighings from a wire, with `parse` and `charconv`),
`examples/linalg_granola.cpp` (amounts that cannot be negative).

Untrusted input: none (numbers, not bytes).
Footprint gate: `linalg_footprint`.

## Files
- `include/vtr/linalg/linalg.hpp`: matrices, factorizations, `lstsq` and `nnls`.
- `include/vtr/linalg/fit.hpp`: the fits and the fitters.
- `include/vtr/linalg/detail/linalg_impl.hpp`, `include/vtr/linalg/detail/fit_impl.hpp`:
  the longer bodies of both.
- `include/vtr/linalg/detail/least_squares.hpp`: the triangle that a fitter keeps.

## Ownership, cancellation, allocation
Values only; no allocation. Matrices live in the caller's objects (a 6x6 is 288 bytes).

## Limits and frames
- Cost is O(N^3) per factorization; intended for N up to about 10.
- `nnls`: at most 3N + 1 outer and N + 1 inner iterations; `converged` is false if the
  bound is reached (not observed in tests).
- `lstsq`: a column is dependent when the columns before it leave at most `rcond` (default
  1e-12) of its own norm.
- `lstsq` and `nnls`: values up to about 1e150, whose squares a double holds. Larger ones,
  infinities, NaNs and an answer that overflows give `finite` false (and `full_rank` or
  `converged` false), with x zero. `nnls` takes a product below 1e-308 for 0, as that of
  two values below 1e-154.
- A fitter holds a triangle of (unknowns + 1) squared numbers, however many points come:
  128 bytes for a line, 192 for two inputs. The first use of `fit_line` in a program is
  about 1.8 KB of code on x86-64 (`-Os`), and each other number of unknowns as much again.
- A fit exists for finite points that determine it, with `lstsq`'s limit for a dependent
  column (1e-12), whose result a double can hold. The misses are not squared, so a line
  through points near 1e200 is found too.

## Known hazards
- **No pivoting in LDL^T or Cholesky.** Correct for symmetric positive definite input,
  which is what covariances and normal matrices are; an indefinite matrix is refused.
- **`converged` does not mean that there is one answer.** With fewer equations than
  unknowns, or columns that depend on each other, `nnls` may give one of endlessly
  many answers that fit equally well, with `converged` true. `full_rank` is false then.
- **`offset()` and `coefficient(k)` of a fit lose digits** when all points are far from 0.
  They are values at 0; a call of the fit counts from the first point and keeps them.

## Not supported
The range in which one new answer of a fit lies, matrices of dynamic sizes, sparse
matrices, pivoted LDL^T for indefinite matrices, SVD and eigendecomposition, single
precision, SIMD paths.

## Verification
`tests/linalg_test.cpp` (`linalg_test`): products and transposes; LDL^T and Cholesky
reconstruct and solve 2000 random SPD matrices with entries spread over six decades;
indefinite, singular and NaN matrices refused; UD reconstructs covariances whose scales
span 30 decades (clock phase, frequency and drift); QR matches the normal equations on
well-conditioned problems and recovers a cubic in raw time units (condition 1e8) where
the normal equations cannot; rank deficiency reported; NNLS equals the best feasible
solution found by enumerating every active set (3000 random problems).
`tests/linalg_exact_test.cpp`, in the same program: `lstsq` and `nnls` against exact
fractions on 20,000 whole-number problems, and with every column and the right side scaled
by 1e-12 to 1e12 in every order of the columns, dependent ones too; a trend over seconds
since 1970; NaN, infinity and overflow in every place. `tests/linalg_fit_test.cpp`
(`linalg_fit_test`): lines against exact fractions on 2,000 sets of whole points; curves
and mixtures that the points follow, also milliseconds since 1970; weights against
repeated points; each reason for no fit; `nnls`'s `full_rank`.
Mutations: `tests/mutations.json`.

## Benchmarks
`benchmarks/linalg_bench.cpp` (`linalg_bench`). 2026-12-25, AMD Ryzen 9 5950X under WSL2,
Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 5 runs, not pinned, under the
machine lock at a load average of 0.94 to 1.14:

| Operation | ns/op |
|---|---|
| 3x3 product | 17.3 |
| 3x3 UD factor | 3.6 |
| 6x6 LDL^T factor and solve | 58.2 |
| 40x4 QR least squares | 771.1 |
| 6x5 non-negative least squares | 2,177.7 |
| a point into a `line_fitter` | 33.2 |
| a point into a `linear_fitter<3>` | 71.6 |
| a line from a fitter's points | 13.7 |
