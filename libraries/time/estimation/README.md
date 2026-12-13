# estimation

Status: experimental (0.1.0). Decision 0032.

Clock state estimation for the GPSDO's disciplining loop and integrity monitoring.

- `kalman.hpp`: `ud_kalman<N>`, a Kalman filter in Bierman-Thornton UD form: Thornton's
  modified weighted Gram-Schmidt time update (singular Q allowed) and Bierman's scalar
  measurement update, with `preview` for gating before updating and per-component
  variances without forming P.
- `clock_model.hpp`: the Zucca-Tavella clock model (phase, frequency, drift) with
  process noise from q1 (white FM), q2 (random-walk FM) and q3 (random-run FM);
  `model_avar`; `fit_noise` (non-negative least squares of r, q1, q2, drift^2 and q3 to
  measured Allan variances, relative-error weighting by EDF); `predicted_phase_variance`
  for holdover bounds.
- `regression.hpp`: `exact_line` (exact sliding-window linear regression over int64
  pairs, irregular x: exact slope, prediction and residual sum of squares as fractions);
  `weighted_line` (double, inverse-variance weights, slope and prediction variances);
  `rls<N>` (exponentially weighted recursive least squares with a covariance cap
  against windup: on the trace, or with a prior variance per parameter, on each
  diagonal entry, which keeps a parameter the data do not excite near its prior;
  `set_theta` replaces the estimate with one known from elsewhere);
  `abg_filter` (alpha-beta-gamma tracker, fading-memory gains).

Units throughout: seconds for phase, dimensionless fractional frequency, 1/s for drift.

Example: `examples/clock_filter.cpp` (noise levels fitted to Allan variances, the UD
Kalman filter tracking a clock, and the predicted phase error after an hour of holdover).

Untrusted input: none (measurement values, not bytes)
Footprint gate: `estimation_footprint`

## Not supported
Extended and unscented filters, square-root information filters, adaptive noise
estimation inside the filter (the noise comes from `fit_noise` on measured stabilities),
flicker noise states (flicker FM and PM are not finite-state; their effect lands on the
neighbouring q terms of a fit), smoothing (RTS).

## Ownership, cancellation, allocation
No allocation. `exact_line` keeps its window in a caller-owned span. Filter objects hold
their state, U and D (a 3-state filter is about 120 bytes).

## Limits and frames
- `ud_kalman<N>`: O(N^3) per prediction, O(N^2) per scalar update; for N up to about 10.
- `exact_line`: |x - first x| and |y| below 2^62; windows up to about 2^20 pairs keep the
  384-bit sums exact.
- `rls<N>`: the covariance trace is capped at N p0, or, given priors, each diagonal
  entry at its prior variance. With the trace cap, collinear features (a feature that
  does not move) let the constant spill onto the other parameters (review NM-1: 29 of
  30 in the test); use priors where a feature may stay constant.
- `fit_noise`: needs at least five averaging times with a positive AVAR (a point whose
  AVAR or tau is not positive, such as a cornered hat's unresolved value, is skipped;
  with fewer than five left the fit is not ok); non-negativity is enforced, so a
  noise type absent from the data fits as zero rather than negative.

## Known hazards
- **The filter is only as good as its noise model.** Q and R must come from `fit_noise`
  on measured stabilities (or a calibrated model) and be checked by an NIS monitor
  (`robust/consistency.hpp`); a wrong model shows there as too large or too small.
- **Gating is the caller's.** `update` applies any measurement; outliers must be rejected
  with `preview` and an NIS gate first.

## Verification
`tests/estimation_test.cpp` (`estimation_test`): the UD filter equals a Joseph-form
reference over 100 random 3-state systems and 200 steps each (states, innovation
variances and covariances to 1e-8 relative); stays positive definite over 10^5 updates
with covariances spanning 30 decades; is NIS-consistent on a simulated clock and keeps
the true phase within 3 sigma 99% of the time; `fit_noise` recovers r and q1 within 30%
and q2 within a factor 2.5 from the exact Allan variances (`stability`) of a simulated
clock with 2^17 samples, and exactly from model points with three spoiled (negative,
zero, NaN), not ok with five spoiled; the holdover prediction variance matches 400 Monte Carlo runs
within 20%; exact line fits are exact on exact data and a sliding window equals a fresh
fit; the weighted line equals QR least squares; RLS identifies and tracks parameters and
does not wind up; the alpha-beta-gamma filter tracks a quadratic phase.

## Performance
`benchmarks/estimation_bench.cpp` (`estimation_bench`). 2026-12-09, Intel Core i7-4810MQ
(Haswell, 2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs,
not pinned, under the machine lock at a load average of 1.0 to 1.2:

| Operation | ns/op |
|---|---|
| 3-state UD Kalman predict + scalar update | 158.2 |
| 6-state UD Kalman predict + two scalar updates | 630.3 |
| exact sliding line fit (window 64), add + slope | 198.5 |
| RLS with 3 parameters | 53.3 |
