# Changelog: fmath

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `sqrt` is WebAssembly's instruction, too, with the same bits as before.
  Usage guide unchanged: a program calls it as before.
- `<vtr/fmath/statistics.hpp>` (decision 0253): `chi2_test`, `share_interval` and
  `compare_shares` give an answer or none, in place of formulas in the caller's program.
- `<vtr/fmath/single.hpp>`: C's fifteen functions for `float`, in whole-number arithmetic,
  within 0.65 units in the last place and with the same bits everywhere. New
  hazard named: "`-ffast-math` gives wrong results,".
- `tan`, `asin` and `acos` (`<vtr/fmath/angles.hpp>`, which `fmath.hpp` includes).
- No compiler option is asked for any more: `fmath_contracted_test` holds the bounds where
  the compiler joins multiplies and adds. The hazard is now named "Contraction changes the
  last digits."
- A usage guide (`USAGE.md`) and three examples in place of `confidence.cpp`; the README
  in the common shape.
- `sqrt` is the target's instruction at run time where it has one for doubles, with the
  bits of the integer root that constant evaluation, software doubles and GCC off x86
  keep: 14.5 instructions where the integer root takes 1,486. `vtr/fmath/sqrt.hpp` is new
  (the square root, `fabs` and the classification functions; `fmath.hpp` includes it).
- Phase 13, the ntp-math review's carried items: the incomplete gamma takes Temme's
  uniform asymptotic expansion for a >= 100 near the transition, so it is right and O(1)
  for any a (P(1e9, 1e9) was 0.124 before phase 8's fix and NaN past 1e10 after it;
  NM-4); Q is formed directly for a < 1 below x = a + 1 (Q(0.005, 1) 3.9e-16 relative,
  was 5.4e-13), and the prefix's exponent in double-double beyond |x/a - 1| = 1/2
  (NM-5); `log` is the double-double logarithm rounded once, within 0.52 ulp of the
  exact value (was 1.21; NM-6). A subnormal a gives a small positive Q instead of 0.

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
