# stability

Status: experimental (0.1.0). Decision 0031.

Names: target `vtr::stability`, include `<vtr/stability/...>`, namespace `vtr::stability`.

Time-stability statistics computed exactly with integer arithmetic (`vtr::wide`), for
driving and observing NTP, PTP, GNSS and oscillators. Input is phase (time error) samples
`x[j]`, `std::int64_t` in the caller's unit (ps, ns, 2^-32 s), uniformly spaced by `tau0`
(given in the same unit). Every result is an exact unreduced fraction `ratio<W>`
(`num / den`), with `to_double()`, `sqrt_to_double()` (the deviation) and
`sqrt_scaled(scale)` (an exact fixed-point deviation, e.g. ADEV in units of 1e-15),
needing neither libm nor an FPU. Errors are `result<T>` (`std::expected`):
`too_few_samples`, `invalid_m`, `overflow`, `history_too_small` (a factor whose span
the history's ring cannot hold: it never gets a term). [USAGE.md](USAGE.md) shows it in
use.

For the ordinary questions there are two whole objects, which own their memory, take
`timebase` offsets and pass over missing readings: `steadiness<Longest>` (the Allan
deviation over 1, 10, 100, ... readings, each with the range that holds the true value 19
times in 20) and `left_alone<Longest, Learn>` (how far the clock is off after times
without its reference). Below them:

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
and a few thousand evaluations at any m (5 ms at m = 1e8), rather than
through the paper's large-J tables; checked against the spread of simulated estimates;
flicker PM, unmodified, follows the paper's convention of phase averaged over one sample,
within 10% of SP 1065's fit up to m = 16 and below it past that, 80 against 99 at
m = 1000, since point samples of flicker PM depend on the measurement bandwidth),
`chi2_interval` (from `fmath`'s chi-squared quantiles), `three_cornered_hat` (individual
variances of three clocks from their pairwise differences: GNSS, OCXO and TCXO in the
GPSDO) and `n_cornered_hat` (the same for any number of marked clocks, by least squares
over every pair: the HAT's ensemble). These are double precision, after the exact
estimate.

The holdover simulation needs the free-running phase; in a steered oscillator that is
the measured phase minus the integrated steering (`gpsdo::steering_ledger`).

Examples: `examples/stability_first.cpp` (`steadiness` on a day's record with holes),
`stability_three.cpp` (three clocks told apart, drawn), `stability_holdover.cpp`
(`left_alone`) and `stability_known.cpp` (a test on clocks whose answer is known).

Untrusted input: none (phase values, not bytes).
Footprint gate: `stability_footprint`.

The Total and Theo estimators have their own EDF and bias factors (decision 0057):
`edf_totvar`, `edf_mtotvar` (also TTOT), `edf_htotvar` and `edf_theo1` in
`confidence.hpp`; `totvar_bias`, `mtotvar_bias` (also TTOT) and `htotvar_bias` in
`total.hpp`, by which an estimate is divided to compare it with AVAR, MVAR or HVAR (the
estimators do not apply them). The EDF and the MTOT and HTOT factors come from exact
values: each estimator is a quadratic form of the record, so for Gaussian power-law noise
its mean and variance are traces (`tests/edf_reference.py`), with no Monte Carlo spread.
TOT and MTOT ship fitted forms (one per m below 8, one across m from 8), Theo1 a table of
585 values interpolated in log m and log((N - m) / m), the bias factors the exact values
to m = 16 and a fit past it; their measured accuracy is in `tests/README.md`
(`total_edf_test`). `edf_reference.py` regenerates all of them (`--fit`, `--theo1`,
`--bias`) and the test's reference table. SP 1065's TOT form agrees with the exact values
for large m; its MTOT and Theo1 forms as recalled do not, and its MTOT bias constants are
up to 12% off, so none of them is used as such.

## Files

Header-only.

- `include/vtr/stability/steadiness.hpp`: `steadiness`, `steadiness_line`, `table_of`, and
  how the kind of noise is found while the readings come.
- `include/vtr/stability/left_alone.hpp`: `left_alone`, `left_alone_line`.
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

## Ownership, cancellation, allocation
No allocation. `steadiness` holds 16 bytes for each reading of its longest span and
`left_alone` 41 for each of both its times, to the next power of two: objects for a
`static`. `history` and `mtie` use storage spans the caller owns and keeps alive.
Estimator objects hold per-factor sums in fixed arrays (K factors, chosen at compile
time). No I/O, no coroutines.

## Limits and frames
- Sample type `int64_t`. Streaming accumulators are 256 bits by default (`AccBits`),
  results 320; batch sums 512 bits, results 640 (Theo 768). Anything that would outgrow
  them returns `error::overflow` (per factor for the streaming estimators), never a
  wrapped value. `stability_test` "accumulators that outgrow their width report overflow"
  checks it.
- Running-sum width PW (default 128): exact for windows up to 2^62 samples (sums), 2^31
  (first moment, PDEV and holdover), 2^20 (second moment, order-2 holdover) with int64
  samples.
- Memory: the ring (8 + 16 x Moments bytes per entry at PW = 128) sized to the largest
  `span()`; MTIE 16 (m + 1) bytes per factor; nothing else outside the objects.
- Cost per sample: O(K) wide operations for the streaming estimators (see Benchmarks).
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
- **An estimator does not see that its history was cleared.** After `history::clear` it
  adds nothing until the count passes where it was. Call its `reset(history)`.
- **A steered clock's record flatters its holdover.** `holdover` takes the record for a
  clock that ran free; from a disciplined one it answers far too little (under 0.1 us for
  6 to 9 us, in five simulated days). Take the steering out first
  (`gpsdo::steering_ledger`).

## Not supported
EDF of TheoBR, and so of TheoH above its boundary: it is not a quadratic form, and its
spread is much wider than Theo1's on short records (simulated EDF 1.9 against Theo1's 5.8
at N = 64, m = 40, white FM; within 4% of it only for white PM), so `edf_theo1` overstates
it; EDF of Theo1 for PM noise past m = 512 (0: its EDF per m keeps changing with m, and
the table does not extrapolate it); gaps in the data below `steadiness` and `left_alone`
(a missing sample must be filled by the caller or the record split); non-overlapping
estimator variants; frequency-data input (convert with x[k+1] = x[k] + y[k] tau0);
modified Hadamard variance; fast (decimated) TheoBR.

## Verification
- `stability_test`: every estimator equals the exact value of an independent rational
  implementation (`tests/reference.py`) on a series with drift, random walk and white
  noise; exact invariances, wrapping running sums, the ring, DAVAR, overflow and errors.
- `stability_steadiness_test`: `steadiness` and `left_alone` equal the estimators beneath
  them to the bit, and their definitions on a record with holes; how often the range
  holds.
- `stability_windowed_test`: each windowed kernel equals a brute-force sum over the
  window, exactly; a noise rise is read within one window.
- `confidence_test`: noise identification, EDF limits, chi-squared interval coverage,
  the three- and N-cornered hats, `edf_greenhall` and the Total bias factors against
  simulation.
- `total_edf_test`: the shipped EDF functions and bias factors against the exact EDF of
  `tests/edf_reference.py`, and that reference against simulation.
- Measured errors and per-test evidence: `tests/README.md`; mutation specs:
  `tests/mutations.json`.

## Benchmarks
`stability_bench`, Clang 20 optimized (linux-clang), not pinned, under the machine lock.
5950X: 2026-12-25, AMD Ryzen 9 5950X, 1-minute load 0.97 to 1.26 on 32 threads,
`tools/bench/collect.py --runs 5 stability_bench`, fastest median of five. i7: 2026-12-09,
Intel Core i7-4810MQ (Haswell, 2.8 GHz), load 1.0 to 1.2, median of 5 per run, fastest of
3 runs. Streaming costs are for each sample, for 16 octave factors (m = 1 .. 32768) or 8
horizons:

| Work | 5950X | i7 |
|---|---|---|
| push + ADEV, 16 factors | 68.8 ns | 202.5 ns |
| push + MDEV, 16 factors | 147.4 ns | 363.5 ns |
| push + PDEV, 16 factors | 188.0 ns | 423.6 ns |
| push + MTIE, 16 factors | 194.9 ns | 642.6 ns |
| push + order-2 holdover, W = 1000, 8 horizons | 1.04 us | 1.90 us |
| `steadiness<10'000>` add | 35.5 ns | not measured |
| `left_alone<3600, 600>` add, 3 times alone | 261.3 ns | not measured |
| MTOTVAR, m = 2, N = 96 (1092 terms) | 0.110 ms (100 ns / term) | 0.216 ms (198 ns / term) |
| Theo1, m = 16, N = 256 (1920 terms) | 7.6 us (4.0 ns / term) | 25.5 us (13 ns / term) |

At one sample per second (NTP, PPS) all streaming estimators together cost well under
0.1% of a core. MTOTVAR recomputes the detrended, reflected value of each sample it
reads with 256-bit multiplies; caching the 9m extension per segment is the obvious
speed-up if long records need it.
