# Changelog: linalg

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A usage guide (`USAGE.md`) and two examples in place of `fit_line.cpp`; the README in the
  common shape, with a hazard that was there and not named: "`converged` does not mean that
  there is one answer.".
- Fixed: `lstsq` compared what was left of a column with the largest column, so a column
  of ones after one of seconds since 1970 was "dependent" and before it was not. It
  compares with the column's own norm: neither a unit nor the order of the columns
  decides.
- Fixed: `nnls` went on past the answer of data that fit exactly. Of 199,998 such
  problems in whole numbers (6 by 3), it returned `converged` false for 20,279, and for
  12 a wrong answer with `converged` true; now 0 and 0. The gradient is compared with its
  own rounding error, and the column that limits a step always leaves.
- `lstsq_result::finite` and `nnls_result::finite`: false for a NaN, an infinity, values
  too large to square (from about 1e150) and an answer that overflows. For these `lstsq`
  gave NaNs or "rank deficient", and `nnls` zeros with `converged` true.
- The longer bodies are in `detail/linalg_impl.hpp`, which `linalg.hpp` includes.
- Experimental: fixed-size matrices, LDL^T, Cholesky, UD, Householder QR least squares
  and non-negative least squares in double precision (decision 0032, proposed).
