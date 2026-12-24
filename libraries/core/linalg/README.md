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

API: `vtr/linalg/linalg.hpp`.

Factorizations return `false` for a matrix that is not positive definite, and `lstsq` a
`full_rank` of `false` for columns that depend on each other, so a covariance that lost
definiteness is visible to the estimator. A NaN in a matrix is refused the same way, and
`lstsq` and `nnls` say `finite` false for one in their data. A NaN in the right-hand side
of a factorization's `solve` comes out in the answer.

Examples: `examples/linalg_first.cpp` (a scale calibrated with five weights),
`examples/linalg_granola.cpp` (amounts that cannot be negative).

Untrusted input: none (numbers, not bytes).
Footprint gate: `linalg_footprint`.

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
  `converged` false), with x zero.

## Known hazards
- **No pivoting in LDL^T or Cholesky.** Correct for symmetric positive definite input,
  which is what covariances and normal matrices are; an indefinite matrix is refused.
- **`converged` does not mean that there is one answer.** `nnls` has no `full_rank`: with
  fewer equations than unknowns, or columns that depend on each other, it gives one of
  endlessly many answers that fit equally well, and `converged` true.

## Not supported
Dynamic sizes, sparse matrices, pivoted LDL^T for indefinite matrices, SVD and
eigendecomposition, single precision, SIMD paths.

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
since 1970; NaN, infinity and overflow in every place. Mutations: `tests/mutations.json`.

## Benchmarks
`benchmarks/linalg_bench.cpp` (`linalg_bench`). 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not
pinned, under the machine lock at a load average of 1.0 to 1.2:

| Operation | ns/op |
|---|---|
| 3x3 product | 25.9 |
| 3x3 UD factor | 15.1 |
| 6x6 LDL^T factor and solve | 139.1 |
| 40x4 QR least squares | 5237.1 |
