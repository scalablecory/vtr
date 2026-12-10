# fmath

Status: experimental (0.1.0). Decision 0032.

Freestanding double-precision math in `vtr/fmath/fmath.hpp`, for estimators and
statistics on targets with no libm: `sqrt`, `exp`, `expm1`, `log`, `log1p`, `lgamma`,
the regularized incomplete gamma functions `gamma_p` and `gamma_q`, `normal_cdf`,
`normal_quantile`, `chi2_cdf`, `chi2_sf` and `chi2_quantile`; and for color (decision
0033) `pow`, `cbrt`, `hypot`, `sin`, `cos`, `atan`, `atan2`, `signbit` and `copysign`. All `constexpr`; no errno,
no global state, no allocation; every iteration bounded; NaN outside each domain.

Accuracy (measured in `fmath_test` against glibc's long double functions rounded to
double, and `sqrt` against the hardware's correctly rounded square root; the same on
x86-64-v3 with FMA, `linux-fma`). One metric for every ulp bound below: the distance in
ulps from the correctly rounded result (the reference rounded to double), which is what
the tests check. Against the exact value the error can be up to half an ulp more;
measured that way (review M3T-14): `log` 1.21 ulp, `atan2` 1.39 (the quotient's rounding;
y = 0x1.e65f29767ddb4p+16, x = 0x1.e553fd6250444p+18), `expm1` 1.47, `log1p` 1.50.

| Function | Accuracy |
|---|---|
| `sqrt` | correctly rounded (equal to glibc on 200,000 random bit patterns, subnormals and exact squares' neighbours); an exact 128-bit integer root (`vtr::wide`) and round-to-nearest-even |
| `exp` | within 1 ulp over the whole normal range |
| `expm1`, `log1p` | within 2 ulp near zero |
| `log` | within 1 ulp over all positive doubles (against the exact value, mpmath: 1.21 ulp at 0x1.67652635b6f23p-1; 0.18% of x in [0.5, 1/sqrt 2) exceed 1 ulp of it, where k = -1 and the reduced log carries its rounding into the result; review NM-6) |
| `lgamma` (x > 0) | 1e-14 relative or absolute; near its zeros at 1 and 2 accurate relative (series about 2 in zeta(k) - 1) |
| `gamma_p`, `gamma_q` | each relative to itself, against mpmath at 400 digits for a from 0.005 to 5e4 (`gamma_reference.inc`, reviews NM-5 and M3T-10): within 6e-13 for a < 0.01 (Q near x = 1 is formed as 1 - P; measured 5.4e-13), 2.5e-13 where \|x / a - 1\| > 0.5 (measured 2.1e-13), 1e-13 where it is 0.11 to 0.5 (6.2e-14) and 4e-14 within 0.11 of the transition (2.9e-14 at a = 5e4: the error grows with the prefix exponent's size, about \|a log1pmx\| eps). Below a = 0.005, Q for x < 1 + a is accurate only absolutely (about 1e-14), and for a subnormal a it is 0 (P is 1 to within 1e-305). a up to about 1e10 (P(a, a) within 1e-12 of its asymptotic at 1e7 to 1e9); NaN beyond the series' or the continued fraction's iteration bound (the series at a = x = 1e13, the fraction at a = 1e16, x = a + 2; both checked) |
| `normal_quantile` | Phi(result) within (1 + z^2) 2e-15 relative of p, down to p = 1e-260 |
| `chi2_quantile` | the CDF (or survival function, for p > 1/2) of the result within 1e-13 relative of p plus a few ulps of x, nu from 0.01 to 1e5; 0 when the quantile is below 2^-1073 |
| `pow` | within 2 + \|y ln x\| / 16 ulp (2 ulp over transfer-curve exponents on (0, 1]), up to the overflow threshold (+-inf beyond it, never NaN); every C99 Annex F special case; `pow(x, 1)` is x |
| `cbrt`, `hypot` | within 1 ulp, subnormals and the whole range included |
| `sin`, `cos` | within 1 ulp for every finite argument (sampled log-uniformly, plus the doubles nearest k pi/2 for every k below 667000 checked against mpmath, worst 0.47 ulp, and Kahan's hardest case) |
| `atan`, `atan2` | within 1 ulp; `atan2`'s signed zeros and infinities as Annex F |

The references are glibc's long double functions rounded to double, not its double
ones: glibc's double `cos` is 8 ulp off at 0x1.6ac5b262ca1ffp+849 (mpmath at 8000 bits
agrees with the long double result) and its `cbrt` is not always within 1 ulp. The
hardest reduction arguments come from `tests/worst_args.py` (mpmath; run with
`tools/reference/python`).

FMA: `detail::two_prod` (the exact product the reductions and `pow` use) takes the
hardware FMA where the target has one (`__FMA__`, `__ARM_FEATURE_FMA`) and Dekker's split
in constant evaluation and elsewhere; both are exact, so results are bit for bit the same
(`fmath_test` compares them on 200,000 products). The polynomial kernels do not use FMA:
a fused Horner step rounds differently, so results would depend on the target, which the
project's floating-point rule forbids (decided by Claude under the 2026-12-09
delegation; `plan/decisions-and-risks.md`).

Methods: `exp` by reduction with a split ln 2 and an accurate expm1 series; `log` by
reduction to [sqrt(1/2), sqrt(2)) and the atanh series; `lgamma` by Stirling's series
above 12 and the zeta series about 2 below, joined by exact recurrences; the incomplete
gamma prefactor x^a e^-x / Gamma(a) in the Stirling-error form (no cancellation for
large a); the series below x = a + 1 and Legendre's continued fraction (modified Lentz)
above; quantiles by Acklam's approximation or Wilson-Hilferty, then safeguarded Halley
iteration (rtsafe-style bisection fallback), in log x for chi-squared. `pow` as
exp(y log x) with log x in double-double (atanh form with s carried in two parts),
as 2 exp(z - ln 2) near overflow;
`cbrt` by Newton from a linear start on [1, 8) and a last step on a double-double
residual; `hypot` by scaling and a corrected square root of a double-double sum; `sin`
and `cos` by Cody-Waite reduction with pi/2 in four parts (152 bits) below 2^19 pi/2 and
Payne-Hanek above (a 192-bit window of a 1280-bit 2/pi table, recomputed in the test
from Machin's formula), then Taylor kernels on the double-double remainder; `atan` by
reduction about 1/2, 1, 3/2 and infinity and an odd series. Series coefficients are
constexpr tables, so no division runs per term.

Example: `examples/confidence.cpp` (chi-squared confidence intervals of a measured
deviation).

Untrusted input: none (numbers, not bytes)
Footprint gate: `fmath_footprint`

## Not supported
Single precision, `tan`, `asin`, `acos`, the gamma function of negative
arguments, the beta and t distributions (not needed yet), rounding modes other than
round to nearest.

## Ownership, cancellation, allocation
Pure functions. No allocation.

## Limits and frames
- `sqrt` uses a 128-bit integer square root: 373 ns measured (Performance), tens of
  times a hardware square root; the estimators do not call it per sample.
- Iteration bounds: 1,000,000 for the incomplete gamma series and continued fraction
  (about 9 sqrt(a) are needed near x = a; a series or fraction that does not converge
  returns NaN, so `chi2_*` return NaN for nu past about 2e10), 400
  for the chi-squared quantile, 4 refinement steps for the normal quantile.

## Known hazards
- **Contraction changes the results.** The accuracy above holds when the compiler does
  not fuse multiplies and adds on its own. vtr builds with `-ffp-contract=off`; a consumer
  built with FMA enabled (`-march=x86-64-v3`, any AArch64) and the compiler's default
  contraction gets different results: measured, `pow` reaches 2 ulp, `cbrt` 0.76 ulp, and
  run time disagrees with constant evaluation. Compile code that includes `fmath` with
  `-ffp-contract=off` (review 2026-12-09, C-FMA1). The library's own explicit FMA
  (`two_prod`) does not change results.
- **The incomplete gamma is slow for huge a.** Near x = a it sums about 9 sqrt(a) terms:
  about 3e5 at a = 1e9 (not timed), and NaN past a of about 1e10 (it used to stop at
  1e4 terms and return a wrong value silently, review NM-4). A uniform asymptotic
  expansion (Temme) would remove both; not implemented.
- **Not a drop-in libm.** Names match the standard ones inside `vtr::fmath`; with `using`
  both in scope, calls are ambiguous (deliberately not resolved silently).

## Verification
`tests/fmath_test.cpp` (`fmath_test`, also in `linux-fma`): the accuracy table above,
each against a long double reference or a closed form evaluated in long double (P(1, x) = 1 - e^-x, P(1/2, x) = erf(sqrt(x)), Q(3, x), chi-squared with 1
and 2 degrees of freedom, the normal distribution through `erfc`), over random arguments
spanning each function's range, plus edge cases (zeros, infinities, NaN, subnormals,
overflow and underflow boundaries) and constant evaluation.

## Performance
`benchmarks/fmath_bench.cpp` (`fmath_bench`). 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not
pinned, under the machine lock at a load average of 1.0 to 1.2:

| Function | ns/call |
|---|---|
| sqrt (correctly rounded, integer root) | 373.3 |
| exp | 32.5 |
| log | 22.0 |
| pow(x, 2.4), x in (0, 1) | 105.8 |
| cbrt | 86.6 |
| hypot | 353.7 |
| sin, \|x\| < 2 pi | 43.9 |
| sin, x near 1e300 (Payne-Hanek) | 97.9 |
| atan2 | 58.6 |
| chi2_quantile(0.975, nu) | 13532.8 |

`sqrt` and `hypot` pay for correct rounding through an integer root (the hardware
instruction is not used, so constant evaluation gives the same bits); a caller on a hot
path that can accept the hardware's (also correctly rounded) result uses
`std::sqrt` at run time.
