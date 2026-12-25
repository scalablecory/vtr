# estimation

Status: experimental (0.1.0). Decision 0032.

Names: target `vtr::estimation`, include `<vtr/estimation/...>`, namespace
`vtr::estimation`.

Clock state estimation for the GPSDO's and the NTP client's disciplining loops, and the
line fits and regressions beside it.

- a filter for one clock, in units, that leaves out readings that cannot be, begins again
  when the clock was set, and says how sure it is;
- the Kalman filter beneath it, in Bierman-Thornton UD form, with gating before an update;
- the Zucca-Tavella clock model, its Allan variance, and its noise levels fitted to
  measured Allan variances; the predicted phase variance for holdover bounds;
- exact and weighted line fits, recursive least squares with a covariance cap against
  windup, and an alpha-beta-gamma tracker.

API: `vtr/estimation/clock_filter.hpp` (`clock_filter`, `plain_crystal`),
`vtr/estimation/kalman.hpp` (`ud_kalman<N>`), `vtr/estimation/clock_model.hpp`
(`model_avar`, `fit_noise`, `predicted_phase_variance`), `vtr/estimation/regression.hpp`
(`exact_line`, `weighted_line`, `rls<N>`, `abg_filter`); each header opens with its
contract.

Units: `clock_filter` takes `timebase`'s; elsewhere seconds for phase, dimensionless
fractional frequency, 1/s for drift.

[USAGE.md](USAGE.md) shows it in use. Examples: `examples/estimation_first.cpp` (a line
and its error), `estimation_set.cpp` (`clock_filter`, and a clock that somebody sets),
`estimation_network.cpp` (a clock followed by `ud_kalman` over an outage, drawn),
`estimation_meter.cpp` (recursive least squares) and `estimation_trouble.cpp` (a wrong
noise, and a test of the error).

Untrusted input: none (measurement values, not bytes).
Footprint gate: `estimation_footprint`.

## Files

Header-only.

- `include/vtr/estimation/clock_filter.hpp`: `clock_filter`, its configuration, `reading`,
  and `plain_crystal`.
- `include/vtr/estimation/kalman.hpp`: `ud_kalman`, the Kalman filter of any number of
  states.
- `include/vtr/estimation/clock_model.hpp`: a clock's transition and noise matrices, its
  Allan variance, and `fit_noise`.
- `include/vtr/estimation/regression.hpp`: the line fits, recursive least squares and
  `abg_filter`.

## Ownership, cancellation, allocation
No allocation. `exact_line` keeps its window in a caller-owned span. Filter objects hold
their state, U and D (a 3-state filter is about 120 bytes).

## Limits and frames
- `ud_kalman<N>`: O(N^3) per prediction, O(N^2) per scalar update; for N up to about 10.
- `exact_line`: |x - first x| and |y| below 2^62; windows up to about 2^20 pairs keep the
  384-bit sums exact.
- `rls<N>`: the covariance trace is capped at N p0, or, given priors, each diagonal
  entry at its prior variance. With the trace cap, collinear features (a feature that
  does not move) let the constant spill onto the other parameters (29 of 30 in the test);
  use priors where a feature may stay constant.
- `fit_noise`: needs at least five averaging times with a positive AVAR (a point whose
  AVAR or tau is not positive, such as a cornered hat's unresolved value, is skipped;
  with fewer than five left the fit is not ok); non-negativity is enforced, so a
  noise type absent from the data fits as zero rather than negative.

## Known hazards
- **The filter is only as good as its noise model.** Q and R must come from `fit_noise`
  on measured stabilities (or a calibrated model) and be checked by an NIS monitor
  (`robust/consistency.hpp`); a wrong model shows there as too large or too small.
- **An error that all readings share is not seen.** `clock_filter::within` holds when each
  reading is wrong by an amount of its own; a network that is slower in one direction
  moves all of them.
- **Gating is the caller's** in `ud_kalman` (`clock_filter` does it). `update` applies any
  measurement; outliers must be rejected
  with `preview` and an NIS gate first. **A gate needs a way out**: after a real step
  every measurement is refused until the process noise has widened the gate, which can
  take hours; count the refusals in a row and call `init` again.
- **An `init` that is refused leaves a filter certain of its state.** `ud_kalman::init`
  returns false for a covariance that is not positive definite (a variance of 0) and keeps
  the covariance it had, which is zero in a new filter; check what it returns.
- **A NaN stays.** Neither `ud_kalman` and `abg_filter` nor the regressions check a
  measurement for one; `clock_filter` leaves it out.
  `weighted_line` divides by zero until it has two different x.

## Not supported
Extended and unscented filters, square-root information filters, adaptive noise
estimation inside the filter (the noise comes from `fit_noise` on measured stabilities),
flicker noise states (flicker FM and PM are not finite-state; their effect lands on the
neighbouring q terms of a fit), smoothing (RTS).

## Verification
- `estimation_clock_filter_test` (8 cases): `clock_filter` equals an independent
  implementation in 50 digits (`tests/clock_filter_reference.py`); the truth is within its
  range 19 times in 20, on 2000 made-up clocks, with readings and an hour after the last;
  a clock that was set is found with the eighth reading; what is left out and counted.
- `estimation_test` (12 cases): `ud_kalman` equals a Joseph-form reference on random
  systems and stays positive definite; `fit_noise` finds a simulated clock's noise; the
  holdover variance matches Monte Carlo runs; the line fits, RLS and the alpha-beta-gamma
  filter against exact or independent answers.
- The figures: `tests/README.md`; mutation specs: `tests/mutations.json`.

## Benchmarks
`benchmarks/estimation_bench.cpp` (`estimation_bench`), Clang 20 optimized (linux-clang),
not pinned, under the machine lock, ns for each operation. 5950X: 2026-12-25, AMD Ryzen 9
5950X, 1-minute load 0.97 to 1.26 on 32 threads, `tools/bench/collect.py --runs 5
estimation_bench`, fastest median of five. i7: 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), load 1.0 to 1.2, median of 5 per run, fastest of 3 runs.

| Operation | 5950X | i7 |
|---|---|---|
| 3-state UD Kalman predict + scalar update | 70.0 | 158.2 |
| 6-state UD Kalman predict + two scalar updates | 308.8 | 630.3 |
| exact sliding line fit (window 64), add + slope | 77.7 | 198.5 |
| RLS with 3 parameters | 28.0 | 53.3 |
| `clock_filter`: `pass` and `add` | 32.1 | not measured |
