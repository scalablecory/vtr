# linalg

Status: experimental (0.1.0). Decision 0032.

Fixed-size dense linear algebra in double precision for clock estimators
(`vtr/linalg/linalg.hpp`). Every dimension is a template parameter; nothing allocates.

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

Factorizations return `false` for a matrix that is not positive definite (or a column set
that is rank deficient) rather than producing NaN, so a covariance that lost
definiteness is visible to the estimator.

Example: `examples/fit_line.cpp` (a phase, frequency and drift fit by QR and by LDL^T,
and a non-negative fit by NNLS).

Untrusted input: none (numbers, not bytes)
Footprint gate: `linalg_footprint`

## Not supported
Dynamic sizes, sparse matrices, pivoted LDL^T for indefinite matrices, SVD and
eigendecomposition, single precision, SIMD paths.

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

## Performance
`benchmarks/linalg_bench.cpp` (`linalg_bench`). 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not
pinned, under the machine lock at a load average of 1.0 to 1.2:

| Operation | ns/op |
|---|---|
| 3x3 product | 25.9 |
| 3x3 UD factor | 15.1 |
| 6x6 LDL^T factor and solve | 139.1 |
| 40x4 QR least squares | 5237.1 |
