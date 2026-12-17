# 0057: EDF of the Total and Theo estimators, and the MTOT and HTOT bias factors

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-11
- Phase: 13
- Governs: `libraries/time/stability/`

## Context
`stability` computes TOTVAR, MTOTVAR, TTOTVAR, HTOTVAR, Theo1, TheoBR and TheoH exactly,
but a confidence interval needs each estimator's equivalent degrees of freedom (EDF), and
MTOT and HTOT need a bias factor to be compared with MVAR and HVAR. Phase 8 shipped none of
these: the NIST SP 1065 constants as recalled disagreed with simulation by up to 12%
(MTOT bias), and the source was not at hand to check them (carried to phase 13).

Every one of these estimators is a quadratic form V = x' A x of the phase record. For
Gaussian noise x = G w (w white), E[V] = tr(AC) and Var[V] = 2 tr((AC)^2) with C = G G',
so EDF = 2 E^2 / Var = tr(AC)^2 / tr((AC)^2) and the bias against another estimator B is
tr(AC) / tr(BC), both exact, with no Monte Carlo spread. `tests/edf_reference.py`
computes them for the discrete power-law noises the tests simulate (white and Kasdin
flicker noise, summed 0 to 3 times).

## Alternatives
1. **Ship SP 1065's empirical forms as published.** Checked against the exact values:
   the TOT form (b T/tau - c) agrees for m >= 16 (within about 3%) and needs AVAR's
   small-m factor below; the MTOT form (Table 8, linear like TOT's: b N/m - c, as
   allantools transcribes it in `ci.py`'s `edf_mtotdev`) is off by tens of percent
   against the exact values (at N = 99, m = 9: +18% white PM, +5% flicker PM, +11% white
   FM, -2% flicker FM, +13% random-walk FM; review P13T-12, which corrected this
   decision's first text, a misrecalled power-law form "wrong by orders of magnitude");
   the Theo1 forms, with r = 0.75 m, are within 5 to 25% and go negative for random-walk
   FM on short records. Too coarse for the confidence intervals the library promises.
2. **Compute the exact EDF at run time.** O(N^3) (or O(m^3) per lag structure with the
   generalized autocovariance), far too slow for an on-line confidence interval and
   heavy on a microcontroller.
3. **Fits and a table made from the exact values (chosen).** TOT and MTOT have smooth
   shapes in N / m for m >= 8 with a small-m correction: fitted forms of seven and ten
   constants per noise. Below m = 8 the shape depends on m itself (odd m differ from
   even), so each m has its own four-constant form in N. Theo1's EDF varies too much with
   both m and N / m near the short records TheoH uses for a smooth fit (generic forms
   left 10 to 20% errors), so a table of log EDF at m = 2^1 .. 2^9 and
   (N - m) / m = 2^-9 .. 2^3, interpolated bilinearly in the logarithms (585 constants),
   with a single-term record (N = m + 1) interpolated between the rows' own single-term
   nodes. The bias factors do not depend on N; they are the exact values for m <= 16 and
   a parity-split fit past it.
4. **Monte Carlo tables.** Each value carries a few percent of spread unless the
   simulation is very long; the quadratic forms give the same quantity exactly.

Pay-for-use: header-only constexpr functions; the constants are local to each function
(or an inline variable used by one), so a program that calls none of them carries none.

## Decision
Alternative 3. `edf_totvar`, `edf_mtotvar` (also TTOT), `edf_htotvar` (exactly MTOT's on
the frequency record with alpha + 2; at m = 1, where it is HVAR, its own form) and
`edf_theo1` in `confidence.hpp`; `mtotvar_bias` and `htotvar_bias` in `total.hpp`.
Measured worst error against the exact values off the fitting grids: TOT 1.1%, MTOT 4.3%
(white PM; 2.1% flicker PM, under 1.7% FM noise), HTOT the same (0.6% at m = 1), Theo1
4% for m >= 8 and 5.7% below, bias factors 2e-4 (flicker FM 5e-4). Coverage: TOT
for alpha 0..-2 and m <= N/2; MTOT alpha 2..-2; HTOT 0..-4; Theo1 2..-2, PM noise only
to m = 512 (its EDF per m keeps changing with m, so the table does not extrapolate it;
0 past it).

TheoBR (and TheoH above its boundary) gets no EDF: it is not a quadratic form (Theo1
times a ratio of estimates), and simulation shows its spread much wider than Theo1's on
short records (EDF 1.9 against Theo1's 5.8 at N = 64, m = 40, white FM), because the
ratio's last terms are AVAR at N / 2 with one or two degrees of freedom. A Monte Carlo
table for it is left open.

## Consequences
- Accuracy is what `total_edf_test` measures against exact values on cells off the
  grids the fits were made on (README "Verification"); a future change to an estimator's
  definition must regenerate the reference (`edf_reference.py`) and refit.
- The reference models discrete noise: random-walk FM is a double sum of white noise
  (adjacent second differences independent), unlike Greenhall's continuous model, which
  `edf_greenhall` follows (10 to 24% apart for HVAR at m = 1, which is why HTOT at m = 1
  has its own form).
- Revisit if SP 1065's own tables become available and differ from the exact values by
  more than the stated accuracy, or if Theo1 is needed past m = 512 for flicker PM.

## Evidence
`libraries/time/stability/tests/edf_reference.py` (the exact computation, the fits and
the tables), `tests/total_edf_test.cpp` (the shipped functions against the reference,
and the reference against the spread of the library's own estimators over simulated
records), 2026-12-11.
