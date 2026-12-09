# Changelog: fmath

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: freestanding sqrt (correctly rounded), exp, expm1, log, log1p, lgamma,
  incomplete gamma, normal and chi-squared distributions and quantiles (decision 0032,
  proposed).
- pow, cbrt, hypot, sin, cos (Payne-Hanek reduction for large arguments), atan, atan2,
  signbit, copysign, for the color library (decision 0033, proposed).
- `two_prod` uses the hardware FMA at run time where the target has one; results are
  unchanged (exact either way). Tests take long double references instead of glibc's
  double functions, and run in the `linux-fma` (x86-64-v3) build too.
