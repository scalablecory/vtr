# stability

Status: experimental (0.1.0). Decision 0031.

Time-stability statistics computed exactly with integer arithmetic (`vtr::wide`), for
driving and observing NTP, PTP, GNSS and oscillators. Input is phase (time error) samples
`x[j]`, `std::int64_t` in the caller's unit (ps, ns, 2^-32 s), uniformly spaced by `tau0`
(given in the same unit). Every result is an exact unreduced fraction `ratio<W>`
(`num / den`), with `to_double()`, `sqrt_to_double()` (the deviation) and
`sqrt_scaled(scale)` (an exact fixed-point deviation, e.g. ADEV in units of 1e-15),
needing neither libm nor an FPU. Errors are `result<T>` (`std::expected`):
`too_few_samples`, `invalid_m`, `overflow`, `history_too_small` (a factor whose span
the history's ring cannot hold: it never gets a term).

Streaming (feed `history::push`, then `update(history)` on each estimator):

| Header | Estimator | Result |
|---|---|---|
| `streaming.hpp` | `adev`, `hdev`, `mdev`, `pdev` (overlapping, K factors) | variance, dimensionless |
| `streaming.hpp` | `tdev`, `tie_rms` | phase units squared |
| `mtie.hpp` | `mtie` (exact sliding max - min, monotonic deques) | phase units |
| `gcodev.hpp` | `gcodev` (Groslambert codeviance of two paired series) | signed variance |
| `davar.hpp` | `davar` (Allan variance of the last Nw samples, slid exactly) | variance |
| `holdover.hpp` | `holdover<K, Order>` (simulated loss at every sample) | mean, mean square, worst error at K horizons |
| `windowed.hpp` | `windowed_adev`, `windowed_mdev`, `windowed_tdev`, `windowed_tie_rms` (any kernel: `windowed_estimator<Kernel, K>`) | the same, over the terms of the last `window` samples |

The windowed estimators answer "how is the oscillator now": each term enters when it
ends and leaves `window` samples later, both exact integer operations, so the value is
the batch estimator over the window at every sample, with no drift from rounding. Their
`span()` is the largest term's span plus the window.

Batch (a span of samples): `total.hpp` `avar`, `hvar`, `totvar`, `mtotvar`, `ttotvar`,
`htotvar`; `theo.hpp` `theo1`, `theobr`, `theoh`; `holdover.hpp` `holdover_errors` (the
whole error trajectory after one loss time T).

`history<Moments, PW>` is a caller-owned ring (power-of-two entries) of samples plus
running sums of `i^k x_i` for k < Moments, kept modulo 2^PW: ADEV, HDEV, TIE, MTIE,
GCODEV and DAVAR need Moments 0; MDEV and TDEV 1; PDEV and order-1 holdover 2; order-2
holdover 3. Each estimator's `span()` is the ring capacity it needs. Window sums are
differences of running sums, so they cost O(1) at any averaging factor and are exact
whenever the true window value fits PW bits, even though the running sums wrap.

Holdover simulation answers "if GNSS had been lost at T, what would the error be at
T + h?": it fits phase and frequency (Order 1) or also drift (Order 2) by least squares
over the last W samples before T, extrapolates, and compares with what the phase record
shows happened. Run over every T it gives an empirical error budget per horizon that
includes the oscillator's real noise and drift; `predict(history, h)` gives the
extrapolation a holdover starting now would use.

Definitions follow NIST SP 1065; the choices where sources differ (PDEV window count,
Theo1's 0.75, TheoBR's n, TheoH's k, uncorrected MTOT and HTOT bias, DAVAR's window
convention) are listed in decision 0031.

`telemetry.hpp`: `deviation_report<Estimator>`, a source for `telemetry::report` that
emits a streaming estimator's deviations as gauges, one per averaging factor, exact fixed
point (`floor(deviation * scale)`, saturating) with a `_terms` counter beside each (0: no
estimate yet), so the lines are the same on every dump. Only a composition that includes
it pays for it.

`confidence.hpp` says how far to trust an estimate: `identify_noise` (lag-1
autocorrelation, Riley and Greenhall 2004), `edf_avar` (SP 1065's equivalent degrees of
freedom of the overlapping AVAR per noise type), `edf_greenhall` (the general algorithm of
Greenhall and Riley 2003 for overlapping AVAR, MVAR/TVAR and HVAR and every power-law
noise, summed over every correlated lag up to 4096 of them and past that in blocks
graded by the distance from the kinks at multiples of m, within 0.05% of the full sum
and a few thousand evaluations at any m (5 ms at m = 1e8; review M3T-13), rather than
through the paper's large-J tables; checked against the spread of simulated estimates;
flicker PM, unmodified, follows the paper's convention of phase averaged over one sample,
within 10% of SP 1065's fit up to m = 16 and below it past that, 80 against 99 at
m = 1000, since point samples of flicker PM depend on the measurement bandwidth: review
M3T-5), `chi2_interval` (from `fmath`'s
chi-squared quantiles), `three_cornered_hat` (individual variances of three clocks
from their pairwise differences: GNSS, OCXO and TCXO in the GPSDO) and `n_cornered_hat`
(the same for any number of marked clocks, by least squares over every pair: the HAT's
ensemble). These are double
precision, after the exact estimate.

The holdover simulation needs the free-running phase; in a steered oscillator that is
the measured phase minus the integrated steering (`gpsdo::steering_ledger`).

Example: `examples/adev_report.cpp` (streaming ADEV at eight averaging times, with the
noise type, degrees of freedom and confidence interval of each).

Untrusted input: none (phase values, not bytes)
Footprint gate: `stability_footprint`

The Total and Theo estimators have their own EDF and bias factors (decision 0057):
`edf_totvar`, `edf_mtotvar` (also TTOT), `edf_htotvar` and `edf_theo1` in
`confidence.hpp`; `totvar_bias`, `mtotvar_bias` (also
TTOT) and `htotvar_bias` in `total.hpp`, by which an estimate is divided to compare it
with AVAR, MVAR or HVAR (the estimators do not apply them). The EDF and the MTOT and HTOT
factors come from exact values: each estimator is a quadratic form of the record, so for
Gaussian power-law noise its mean and variance are traces (`tests/edf_reference.py`),
with no Monte Carlo spread. TOT and MTOT ship fitted forms (one per m below 8, one
across m from 8), Theo1 a table of 585 values interpolated in log m and
log((N - m) / m), the bias factors the exact values to m = 16 and a fit past it;
accuracy as measured is under "Verification". `edf_reference.py` regenerates all of them
(`--fit`, `--theo1`, `--bias`) and the test's reference table. SP 1065's TOT form
agrees with the exact values for large m; its MTOT and Theo1 forms as recalled do not,
and its MTOT bias constants are up to 12% off, so none of them is used as such.

## Files

Header-only.

- `include/vtr/stability/ratio.hpp`: `ratio`, an exact variance as an unreduced fraction
  of wide integers, with conversions that need neither libm nor an FPU; `error` and
  `result`.
- `include/vtr/stability/history.hpp`: `history`, the ring of recent phase samples (with
  running moment sums) the streaming estimators read.
- `include/vtr/stability/streaming.hpp`: the streaming overlapping estimators `adev`,
  `hdev`, `mdev`, `tdev`, `pdev` and `tie_rms` over K averaging factors, and `octaves`.
- `include/vtr/stability/windowed.hpp`: `windowed_estimator` and its `windowed_*` forms,
  the streaming estimators over the newest window of samples only.
- `include/vtr/stability/mtie.hpp`: `mtie`, streaming MTIE with monotonic deques.
- `include/vtr/stability/davar.hpp`: `davar`, the streaming dynamic Allan variance.
- `include/vtr/stability/gcodev.hpp`: `gcodev`, the streaming Groslambert codeviance of
  two series measured against independent references.
- `include/vtr/stability/total.hpp`: the batch estimators `avar`, `hvar`, `totvar`,
  `mtotvar`, `ttotvar` and `htotvar` over a whole record, and the Total bias factors.
- `include/vtr/stability/theo.hpp`: `theo1`, `theobr` and `theoh` for averaging times up
  to 75% of the record.
- `include/vtr/stability/confidence.hpp`: `identify_noise`, the EDF functions,
  `chi2_interval`, and the three- and N-cornered hat.
- `include/vtr/stability/holdover.hpp`: `holdover`, the drift a clock would have shown
  had its reference been lost at a given time.
- `include/vtr/stability/telemetry.hpp`: `deviation_report`, an estimator's deviations as
  telemetry gauges (its own header, so a composition that does not export pays nothing).

## Not supported
EDF of TheoBR, and so of TheoH above its boundary: it is not a quadratic form, and its
spread is much wider than Theo1's on short records (simulated EDF 1.9 against Theo1's
5.8 at N = 64, m = 40, white FM; within 4% of it only for white PM), so `edf_theo1`
overstates it; EDF of Theo1 for PM noise past m = 512 (0: its EDF per m keeps changing
with m, and the table does not extrapolate it); gaps in the
data (a missing sample must be filled by the caller or the record split); non-overlapping
estimator variants; frequency-data input (convert with x[k+1] = x[k] + y[k] tau0);
modified Hadamard variance; fast (decimated) TheoBR.

## Ownership, cancellation, allocation
No allocation. `history` and `mtie` use storage spans the caller owns and keeps alive.
Estimator objects hold per-factor sums in fixed arrays (K factors, chosen at compile
time). No I/O, no coroutines.

## Limits and frames
- Sample type `int64_t`. Streaming accumulators are 256 bits by default (`AccBits`),
  results 320; batch sums 512 bits, results 640 (Theo 768). Anything that would outgrow
  them returns `error::overflow` (per factor for the streaming estimators), never a wrapped
  value. `stability_test` "accumulators that outgrow their width report overflow" checks
  it.
- Running-sum width PW (default 128): exact for windows up to 2^62 samples (sums), 2^31
  (first moment, PDEV and holdover), 2^20 (second moment, order-2 holdover) with int64
  samples.
- Memory: the ring (8 + 16 x Moments bytes per entry at PW = 128) sized to the largest
  `span()`; MTIE 16 (m + 1) bytes per factor; nothing else outside the objects.
- Cost per sample: O(K) wide operations for the streaming estimators (see Performance).
  Batch: AVAR, HVAR, TOTVAR O(N); MTOTVAR, TTOTVAR, HTOTVAR O(N m); Theo1 O(N m);
  TheoBR O(N^3) (it averages about N/6 Theo1 evaluations).
- Theo1 is exact while lcm(1..m/2) < 2^128 (m <= 176); beyond, rounded at 2^-64 per
  weighted sum (`estimate::exact` false). TheoBR is always rounded (2^-64 relative).

## Known hazards
- **Samples that leave the ring before `update` are lost.** Calling `update` once after
  several pushes is the same as after each push, but terms whose samples have left the
  ring are skipped; MTIE and DAVAR restart their windows from the oldest held sample.
  Size the ring to the largest `span()` plus the longest gap between `update` calls.
- **The Total estimators are returned biased.** Divide TOT by `totvar_bias(N, m, alpha)`
  (SP 1065's factor; simulation reproduces it within 0.05, which resolves the flicker-FM
  term only at large m / N), MTOT and TTOT by `mtotvar_bias(m, alpha)` and HTOT by
  `htotvar_bias(m, alpha)` to compare them with AVAR, MVAR (TVAR) and HVAR. MTOT reads
  low by up to a third: 0.995 (white PM) to 0.679 (random-walk FM) at large m, 1/2 at
  m = 1. The factor depends on the noise type, which `identify_noise` estimates.
- **The EDF depends on the noise model.** The exact values behind the EDF functions are
  for discrete power-law noise (white or Kasdin flicker noise, summed); random-walk FM
  as a double sum has independent second differences, so at m = 1 its EDF is N - 2, where
  Greenhall's continuous model (`edf_greenhall`, and `edf_htotvar` at m = 1, which is
  HVAR) gives less. A misidentified noise type moves the EDF more than any of these.
- **TheoBR's bias factor is noisy on short records** (0.7 to 1.3 across white-FM
  realizations of 1200 samples), because it averages out to AVAR(N/2), which has few
  terms; this is the estimator as defined, not an arithmetic error.
- **Flicker FM is misread as random walk on short records.** The lag-1 identifier names
  exact white PM, white FM and random-walk FM reliably, and flicker FM on long records
  (8192 points at m = 1); with a few hundred decimated points its estimate drifts toward
  -1.5 and may round to -2. The EDF then chosen is the smaller one, so the interval is
  wider, not narrower. `identify_noise` uses at most `scratch.size()` points.

## Verification
`tests/stability_test.cpp` (`stability_test`, 17 cases): every estimator equals the exact
value from `tests/reference.py`, an independent `fractions.Fraction` implementation
written from the published definitions (no prefix sums, scaling or orthogonal
polynomials; holdover by normal equations), on a 256-sample series with drift, random
walk and white noise (values in `tests/golden.inc`, regenerated by running the script).
Exact rows compare by cross-multiplication; Theo1 beyond m = 176 and TheoBR within 1e-15.
Also: exact invariances (a frequency offset leaves AVAR, TOTVAR, MTOTVAR unchanged; a
frequency drift leaves HVAR, HTOTVAR and order-2 holdover unchanged); running sums that
wrap 64 bits every 16 samples give the same results as 128-bit ones; `update` after
several pushes equals `update` after each; samples lost from the ring; DAVAR following a
16-fold noise step and returning to exactly a fresh window's value; overflow; error
cases; ratio conversions; white-FM expectations (TOTVAR ~ AVAR, HTOTVAR ~ HVAR,
Theo1(m) ~ AVAR(0.75 m)).

`tests/windowed_test.cpp` (`stability_windowed_test`): each windowed kernel (ADEV, HDEV,
MDEV, TDEV, TIE, PDEV) equals a brute-force sum of the kernel's own terms over the window,
compared exactly (as doubles from one exact value), every 97 samples of 3000 including
the first window; a tenfold rise of white PM is read within one window while the
cumulative ADEV still shows the quiet part; a factor whose span exceeds the history is
`history_too_small`; the telemetry export of a windowed estimator.

`tests/confidence_test.cpp` (`confidence_test`): noise identification on white PM,
white FM and random-walk FM at m = 1, 4, 16 over five seeds, and on exact (Kasdin)
flicker FM; EDF limits; the 90% chi-squared interval with SP 1065's EDF covers the true
white-FM AVAR in 84 to 96% of 400 records at m = 4 and 32; the three-cornered hat
recovers variances 1, 4 and 9 within 10 to 15%, and the N-cornered hat 1, 4, 9, 16 and
25 within 15% (an unmarked sixth clock ignored; exact on exact pair sums). `edf_greenhall` against the EDF of 400
simulated records (2 mean^2 / variance) for AVAR, MVAR and HVAR on white PM, white FM,
flicker FM and random-walk FM at several m, within 20%; against SP 1065's AVAR formulas
within 10%; its refusals. The Total bias factors against the ratio of means over 300
simulated records.

`tests/total_edf_test.cpp` (`total_edf_test`): the shipped EDF functions against the
exact EDF of `tests/edf_reference.py` (`edf_reference.inc`, 355 rows, most off the grids
the fits and the table were made on). Measured worst relative error, there and (Theo1)
on 335 further cells: TOT 0.3% (1.1% on the fitting grid), MTOT and HTOT 4.3% for white
PM, 2.1% flicker PM, 1.7% for the FM noises (HTOT at m = 1: 0.6%), Theo1 4% for m >= 8
and 5.7% below (the test's bounds: 1.5%, 5% / 3%, 1%, 4.5% / 6%). The MTOT and HTOT bias
factors against the exact ratio of expectations within 2e-4 (flicker FM 5e-4: its
discrete model is not quite stationary, so the factor moves with N; measured 4.7e-4),
the tail at odd and even m to 256 within 3e-5, and their limits. The reference
itself against the library's own estimators over 300 simulated records per cell (the
spread, 2 mean^2 / variance, and the ratio of means), two cells for each estimator
(16 cells at 500 records agreed within 10%, run once: 760 s under ASan); and TheoBR's
spread against `edf_theo1`. HTOT's EDF equal to MTOT's on the frequency record,
and refusals (odd m for Theo1, m past N/2 for TOT, PM noise for TOT, a 3m that wraps).
Mutations (`tools/mutate.py`), each killed by `total_edf_test`: a constant of the TOT
form for m >= 8, of TOT's m = 4 form, every small m reading m = 1's row; the same two
constants for MTOT and its segment count one short; HTOT on N instead of N - 1 values; a
constant of HTOT's m = 1 form; two Theo1 table nodes; Theo1's single-term interpolation
off; its linear extension past t = 8 flat; PM noise covered past m = 512; TOT past N / 2;
MTOT below 3m; a bias tail constant, a bias table value, HTOT's bias without the + 2,
and the bias tail without its parity split.

## Performance
Measured 2026-12-09, Intel Core i7-4810MQ (Haswell, 2.8 GHz), Clang 20 -O2 (linux-clang),
`stability_bench`, median of 5 per run, fastest of 3 runs, not pinned, under the machine
lock at a load average of 1.0 to 1.2 (the 2026-12-08 run at load 11 was 2 to 25% slower).
Streaming costs are per sample, for 16 octave factors (m = 1 .. 32768) or 8 horizons:

| Work | Time |
|---|---|
| push + ADEV, 16 factors | 202.5 ns / sample |
| push + MDEV, 16 factors | 363.5 ns / sample |
| push + PDEV, 16 factors | 423.6 ns / sample |
| push + MTIE, 16 factors | 642.6 ns / sample |
| push + order-2 holdover, W = 1000, 8 horizons | 1.90 us / sample |
| MTOTVAR, m = 2, N = 96 (1092 terms) | 0.216 ms (198 ns / term) |
| Theo1, m = 16, N = 256 (1920 terms) | 25.5 us (13 ns / term) |

At one sample per second (NTP, PPS) all streaming estimators together cost well under
0.1% of a core. MTOTVAR recomputes the detrended, reflected value of each sample it
reads with 256-bit multiplies; caching the 9m extension per segment is the obvious
speed-up if long records need it.
