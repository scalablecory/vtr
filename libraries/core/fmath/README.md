# fmath

Status: experimental (0.1.0). Decision 0032.

Names: target `vtr::fmath`, include `<vtr/fmath/...>`, namespace `vtr::fmath`.

Freestanding double-precision math in `vtr/fmath/fmath.hpp` (`vtr/fmath/sqrt.hpp` alone
has `sqrt`, `fabs`, `isnan`, `isinf` and `isfinite`), for estimators and statistics on
targets with no libm: `sqrt`, `exp`, `expm1`, `log`, `log1p`, `lgamma`, the regularized
incomplete gamma functions `gamma_p` and `gamma_q`, `normal_cdf`, `normal_quantile`,
`chi2_cdf`, `chi2_sf` and `chi2_quantile`; and for color (decision 0033) `pow`, `cbrt`,
`hypot`, `sin`, `cos`, `atan`, `atan2`, `signbit` and `copysign`. All `constexpr`; no
errno, no global state, no allocation; every iteration bounded; NaN outside each domain,
except that the chi-squared functions take a negative x as 0. [USAGE.md](USAGE.md) shows
it in use.

- `vtr/fmath/angles.hpp`, which `fmath.hpp` includes: `tan`, `asin` and `acos`.
- `vtr/fmath/single.hpp`: C's functions for `float`, in whole-number arithmetic: `sqrtf`,
  `cbrtf`, `hypotf`, `expf`, `expm1f`, `logf`, `log1pf`, `powf`, `sinf`, `cosf`, `tanf`,
  `asinf`, `acosf`, `atanf`, `atan2f` (decision 0253).
- `vtr/fmath/statistics.hpp`: `chi2_test` and `share_interval`, whose
  answers are optional.

Accuracy (measured in `fmath_test` against glibc's long double functions rounded to
double, and `sqrt` against the hardware's correctly rounded square root; the same on
x86-64-v3 with FMA, `linux-fma`). One metric for every ulp bound below: the distance in
ulps from the correctly rounded result (the reference rounded to double), which is what
the tests check. Against the exact value the error can be up to half an ulp more; measured
that way (review M3T-14): `atan2` 1.39 (the quotient's rounding; y =
0x1.e65f29767ddb4p+16, x = 0x1.e553fd6250444p+18), `expm1` 1.65 (near 1.039), `log1p`
1.50; `log` is checked against the exact value directly (0.511 ulp).

| Function | Accuracy |
|---|---|
| `sqrt` | correctly rounded (equal to glibc on 200,000 random bit patterns, subnormals and exact squares' neighbours); the target's instruction at run time where it has one, else an exact 128-bit integer root (`vtr::wide`) and round-to-nearest-even, with the same bits (`fmath_sqrt_test`) |
| `exp` | within 1 ulp over the whole normal range |
| `expm1`, `log1p` | within 2 ulp near zero |
| `log` | within 0.52 ulp of the exact value over all positive doubles (the double-double logarithm rounded once; against mpmath on 1066 arguments, `log_reference.inc`, 600 of them in [0.5, 1/sqrt 2) where the double-only form reached 1.21 ulp, review NM-6: worst 0.511 ulp) |
| `lgamma` (x > 0) | 1e-14 relative or absolute; near its zeros at 1 and 2 accurate relative (series about 2 in zeta(k) - 1) |
| `gamma_p`, `gamma_q` | each relative to itself, for any a > 0 (no iteration limit is reachable), against mpmath (`gamma_reference.inc`, a from 1e-300 to 1e15, reviews NM-4, NM-5 and M3T-10). For a >= 1 beyond \|x / a - 1\| = 1/2 (the exponent in double-double): within 8 eps (measured 5.88 on 49 rows; the double form was up to 2323 eps off). Elsewhere within c (1 + \|e\|) eps, e = a (log(x/a) - (x/a - 1)) the prefix's exponent (the result's own condition number in x, up to about 700 for a normal result): c = 8 for a < 1 (Q formed directly below x = a + 1; measured 6.1 on 151 rows, a down to 1e-300), 6 for a >= 100 within 1/2 (Temme's expansion; 4.0 on 123, a up to 1e15) and 5 for 1 <= a < 100 within 1/2 (3.53 on 28). In plain relative terms that is about 1.4e-15 where \|e\| is small and up to about 1e-12 for results near 1e-300 near the transition. At the review's worst arguments: Q(0.005, 1) 3.9e-16 (was 5.4e-13), P(1431, 1057) 6.7e-15 (was 1.7e-14), P(3000, 1450) and Q(5000, 8100) correctly rounded (were 8.2e-14 and 5.2e-13). For a subnormal a, P is 1 (to within 1e-305) and Q its small positive complement, accurate absolutely (subnormal) |
| `normal_cdf` | not bounded by a test in ulps; the worst of 300,000 random arguments against glibc's `erfcl` was 64 ulp from -5 to 5 and 1,051 from -37 to -5 (2.4e-13 relative) |
| `normal_quantile` | Phi(result) within (1 + z^2) 2e-15 relative of p, down to p = 1e-260 |
| `chi2_quantile` | the CDF (or survival function, for p > 1/2) of the result within 1e-13 relative of p plus a few ulps of x, nu from 0.01 to 1e5; within 2e-9 of SciPy at p = 0.025, nu = 1e8 and 1e9 (review NM-4: 8.4e-6 off before); 0 when the quantile is below 2^-1073 |
| `pow` | within 2 + \|y ln x\| / 16 ulp (2 ulp over transfer-curve exponents on (0, 1]), up to the overflow threshold (+-inf beyond it, never NaN); every C99 Annex F special case; `pow(x, 1)` is x |
| `cbrt`, `hypot` | within 1 ulp, subnormals and the whole range included |
| `sin`, `cos` | within 1 ulp for every finite argument (sampled log-uniformly, plus the doubles nearest k pi/2 for every k below 667000 checked against mpmath, worst 0.47 ulp, and Kahan's hardest case) |
| `atan`, `atan2` | within 1 ulp; `atan2`'s signed zeros and infinities as Annex F |
| `tan` | within 1 ulp of the exact value for every finite argument (sampled as `sin`, and next to the first 100,000 quarter turns; worst 0.82) |
| `asin`, `acos` | within 1.3 ulp of the exact value (a million random arguments, most of them small or next to the ends; worst 1.14 and 1.22) |

The functions for `float`, in units of the last place of a `float`, against the exact
value. Those of one argument were compared with `long double` at every `float` there is
(`tests/fmath_single_all.cpp`, 2026-12-25), the others at 500,000 pairs in the test:

| Function | Worst |
|---|---|
| `sqrtf` | correctly rounded |
| `logf`, `log1pf` | 0.51 |
| `cbrtf`, `expf`, `sinf`, `cosf`, `tanf` | 0.53 |
| `expm1f` | 0.55 |
| `asinf`, `acosf`, `atanf` | 0.65 |
| `powf`, `hypotf` | 0.54, 0.51 |
| `atan2f` | 0.65 (0.61 among the pairs, but `atan2f(x, 1)` is `atanf(x)`) |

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
reduction to [sqrt(1/2), sqrt(2)) and the atanh series in double-double, rounded once;
`lgamma` by Stirling's series
above 12 and the zeta series about 2 below, joined by exact recurrences; the incomplete
gamma prefactor x^a e^-x / Gamma(a) as a exp(a log x - x - lgamma(1 + a)) for a < 1 and
in the Stirling-error form above (no cancellation for large a; the exponent
a (log(x/a) - (x/a - 1)) by the log1pmx series within |x/a - 1| <= 1/2 and in
double-double beyond); for a >= 100 within |x/a - 1| <= 1/2, Temme's uniform asymptotic
expansion (erfc plus nine terms in 1/a, each a 24-term Taylor polynomial in eta, the
coefficients derived in exact rationals by `tests/temme_coefficients.py`); otherwise
the series below x = a + 1 and Legendre's continued fraction (modified Lentz) above,
and below x = a + 1 for a < 1, Q directly as -expm1(u) - a e^u sum (-x)^n / (n! (a + n));
quantiles by Acklam's approximation or Wilson-Hilferty, then safeguarded Halley
iteration (rtsafe-style bisection fallback), in log x for chi-squared. `pow` as
exp(y log x) with log x in double-double (atanh form with s carried in two parts),
as 2 exp(z - ln 2) near overflow;
`cbrt` by Newton from a linear start on [1, 8) and a last step on a double-double
residual; `hypot` by scaling and a corrected square root of a double-double sum; `sin`
and `cos` by Cody-Waite reduction with pi/2 in four parts (152 bits) below 2^19 pi/2 and
Payne-Hanek above (a 192-bit window of a 1280-bit 2/pi table, recomputed in the test
from Machin's formula), then Taylor kernels on the double-double remainder; `atan` by
reduction about 1/2, 1, 3/2 and infinity and an odd series. Series coefficients are
constexpr tables, so no division runs per term. `tan` is the quotient of `sin`'s and
`cos`'s double-double sums, and `asin` and `acos` take `atan` of such a quotient. The
functions for `float` take the number apart, evaluate one polynomial (Chebyshev's, from
`tests/single_coefficients.py`) with products of 32 bits, and round once; angles are
reduced with 96 of the 224 bits of 2/pi that a `float` can need.

Examples: `examples/fmath_first.cpp` (a dimmer's table, computed by the compiler),
`examples/fmath_tilt.cpp` (a spirit level, in `float`), `examples/fmath_dice.cpp` (a
chi-squared test), `examples/fmath_kicks.cpp` (the same against a formula),
`examples/fmath_poll.cpp` (Wilson's interval of a share).

Untrusted input: none (numbers, not bytes).
Footprint gate: `fmath_footprint`.

## Files
- `include/vtr/fmath/fmath.hpp`: the functions for `double` and the distributions.
- `include/vtr/fmath/sqrt.hpp`: `sqrt` and the classification of doubles alone.
- `include/vtr/fmath/angles.hpp`: `tan`, `asin`, `acos`.
- `include/vtr/fmath/statistics.hpp`: `chi2_test`, `share_interval`.
- `include/vtr/fmath/single.hpp`: the functions for `float`.
- `include/vtr/fmath/detail/single_impl.hpp`,
  `include/vtr/fmath/detail/single_tables.hpp`: their bodies and coefficients.

## Ownership, cancellation, allocation
Pure functions. No allocation.

## Limits and frames
- `sqrt` is the target's instruction at run time on x86-64, on AArch64 and on 32-bit Arm
  and RISC-V with double precision in hardware (`detail::sqrt_is_instruction`, from the
  compiler's own macros). In constant evaluation, with software doubles (Cortex-M33,
  RV32IMAC) and with GCC for anything but x86, whose builtin can be a call to libm, it is
  an exact 128-bit integer root: about a hundred times the instructions (Benchmarks).
- Iteration bounds: 1,000,000 for the incomplete gamma series and continued fraction, a
  guard that no argument reaches (they run only where about 90 terms or fewer are
  needed: a < 100, or x more than a / 2 from a; Temme's expansion is O(1) for any a; a
  series or fraction that did not converge would return NaN, checked directly), 40
  terms for the small-a Q, 400 for the chi-squared quantile, 4 refinement steps for the
  normal quantile.
- The Temme coefficients are a 9 x 24 table of doubles (1.7 KiB of read-only data in
  any binary that calls `gamma_p`, `gamma_q` or the chi-squared functions).

## Known hazards
- **Contraction changes the last digits.** vtr builds with `-ffp-contract=off`. A consumer
  with FMA enabled (`-march=x86-64-v3`, any AArch64) whose compiler joins multiplies and
  adds gets results within the bounds above (`fmath_contracted_test`), but other last bits
  than another machine, or than constant evaluation. For equal bits compile with
  `-ffp-contract=off` (review 2026-12-09, C-FMA1). The functions for `float` are the same
  either way, and so is the library's own explicit FMA (`two_prod`).
- **`-ffast-math` gives wrong results,** also from the functions for `float`: checks for a
  NaN are removed and subnormal numbers become 0 (`log1pf` below -1 was a finite number
  with GCC 14).
- **Not a drop-in libm.** Names match the standard ones inside `vtr::fmath`; with `using`
  both in scope, calls are ambiguous (deliberately not resolved silently).

## Not supported
The gamma function of negative arguments, a test for the difference between two shares
(decision 0253, "Not now"), the beta and t distributions (not needed yet),
the distributions for `float`, rounding modes other than round to nearest.

## Verification
`fmath_test` (also in `linux-fma`) checks the accuracy table above against long double
references, closed forms and mpmath tables, over random arguments spanning each
function's range, the edge cases (zeros, infinities, NaN, subnormals, the overflow and
underflow boundaries) and constant evaluation; results are the same bit for bit with
hardware FMA and with Clang. The per-test evidence is in `tests/README.md`; the mutation
specs are in `tests/mutations.json`. It is not built for Windows, whose long double is a
double; the example and the benchmark run there.

`fmath_single_test` (6 cases) compares the functions for `float` with `long double`, each
special value with each, and constants with run time; `fmath_angles_test` (3 cases) does
so for `tan`, `asin` and `acos`; `fmath_statistics_test` (8 cases) compares with exact
tails and checks each question without an answer. `fmath_contracted_test` runs the
accuracy tests for `double` where the compiler joins multiplies and adds (`linux-fma`,
`linux-aarch64`).

`fmath_sqrt_test` (4 cases) compares the two evaluations of `sqrt` bit for bit: run time
against 600 results computed by the compiler, the integer root against the instruction
and the host's `std::sqrt` on 600,000 arguments (squares next to a rounding boundary,
exact squares and their neighbours, subnormals, every exponent), and the zeros,
infinities, NaNs and negatives. `freestanding_link_probe` takes a square root in an image
with no libm.

## Benchmarks
`benchmarks/fmath_bench.cpp` (`fmath_bench`). 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not
pinned, under the machine lock at a load average of 1.0 to 1.2:

| Function | ns/call |
|---|---|
| sqrt (by the integer root; run time takes the instruction since) | 373.3 |
| exp | 32.5 |
| log (the double-only form this table measured; the double-double form's number belongs in this row, from `fmath_bench`) | 22.0 |
| pow(x, 2.4), x in (0, 1) | 105.8 |
| cbrt | 86.6 |
| hypot (its square root by the integer root) | 353.7 |
| sin, \|x\| < 2 pi | 43.9 |
| sin, x near 1e300 (Payne-Hanek) | 97.9 |
| atan2 | 58.6 |
| chi2_quantile(0.975, nu) (square roots by the integer root) | 13532.8 |

What the square root instruction changed, in instructions per operation, which the
machine and its load do not change (`tools/perf/insn.py`, linux-clang, 2,000 iterations;
a square root takes longer than an addition, so times fall by less):

| Benchmark | By the integer root | By the instruction |
|---|---|---|
| `fmath: sqrt` | 1,486.4 | 14.5 |
| `fmath: hypot` | 1,413.8 | 159.5 |
| `fmath: chi2_quantile(0.975, nu)` | 31,197.6 | 19,565.0 |
| `ntp: full client takes a reply` (`ntp_bench`) | 24,051.6 | 8,383.7 |

The table of times has no run with the instruction yet, nor of `tan`, `asin` and the
functions for `float`, which the benchmark has.
