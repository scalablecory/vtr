# Changelog: fmath

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- M3 review: the incomplete gamma prefix takes log x - log a when x / a overflows, so
  `gamma_p` and `gamma_q` stay in [0, 1] (M3T-2); a subnormal a gives P = 1, Q = 0 below
  x = 1 instead of NaN. `expm1(-0)` is -0 (M3T-15). The accuracy rows of the incomplete
  gamma are checked against an mpmath table (`gamma_reference.inc`, M3T-10) and restated
  from it (near the transition the error grows with a: 2.9e-14 at 5e4, not 1e-15); the
  continued fraction's NaN past its bound is tested (M3T-8); one ulp metric, stated, for
  the whole table (M3T-14).
- Experimental: freestanding sqrt (correctly rounded), exp, expm1, log, log1p, lgamma,
  incomplete gamma, normal and chi-squared distributions and quantiles (decision 0032,
  proposed).
- Phase 8, from the ntp-math review: the incomplete gamma sums up to 1e6 terms (a to
  about 1e10) and returns NaN where it does not converge, instead of a truncated sum
  (NM-4); `log1p(+inf)` is +inf (NM-7); the README states the measured accuracy of `log`
  and the incomplete gamma (NM-5, NM-6).
- pow, cbrt, hypot, sin, cos (Payne-Hanek reduction for large arguments), atan, atan2,
  signbit, copysign, for the color library (decision 0033, proposed).
- `two_prod` uses the hardware FMA at run time where the target has one; results are
  unchanged (exact either way). Tests take long double references instead of glibc's
  double functions, and run in the `linux-fma` (x86-64-v3) build too.
