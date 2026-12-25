# robust

Status: experimental (0.1.0). Decision 0032.

Names: target `vtr::robust`, include `<vtr/robust/...>`, namespace `vtr::robust`.

Streaming statistics for measurement filtering and integrity monitoring of clock sources.
Each statistic takes one sample at a time in bounded memory, and the integer ones are
exact. Header-only.

- outliers thrown out of a sensor's readings, and a small lasting change found, both in
  the readings' own unit;
- exact and weighted moments, mergeable across sources;
- a sliding window with median, MAD and Hampel outlier rejection;
- one streaming quantile in constant memory;
- CUSUM change detection;
- Kalman filter consistency (normalized innovation squared).

[USAGE.md](USAGE.md) shows it in use. Examples: `examples/robust_first.cpp` (outliers
thrown out of a sensor's readings), `robust_creep.cpp` (a small step found, drawn),
`robust_slow.cpp` (quantiles of response times), `robust_trouble.cpp` (what refuses too
much, and a test that counts it) and `robust_rates.cpp` (false alarms, delays and errors,
counted).

Untrusted input: none (measurement values, not bytes).
Footprint gate: `robust_footprint`.

## Files

- `include/vtr/robust/outliers.hpp`: `outliers<Window>` (a Hampel filter over doubles that
  owns its window), `outlier_config`.
- `include/vtr/robust/creep.hpp`: `creep` (`cusum` in the unit of the readings, which it
  numbers itself), `creep_config`, `change`.
- `include/vtr/robust/moments.hpp`: `exact_moments` and `exact_covariance` (int64
  samples, exact sums in wide integers, exact mean / variance / covariance / slope as
  fractions, mergeable); `weighted_moments` (double, West's stable weighted update,
  mergeable); `ew_moments` (exponentially weighted mean and variance).
- `include/vtr/robust/rolling.hpp`: `rolling_window` (the last W int64 samples in arrival
  and sorted order: min, max, order statistics, median and MAD, exact as 2x and 4x
  values) and `hampel` (outlier when beyond k scaled MADs of the median; exact rational
  threshold; a floor on the MAD for constant windows).
- `include/vtr/robust/quantile.hpp`: `p2_quantile` (Jain and Chlamtac's P-squared,
  constant memory).
- `include/vtr/robust/change.hpp`: `cusum` (two-sided Page CUSUM with onset and shift
  estimates).
- `include/vtr/robust/consistency.hpp`: `nis` (normalized innovation squared, scalar or
  vector via LDL^T), `nis_gate` (per-sample chi-squared gate), `nis_monitor<N>` (window
  mean against two-sided chi-squared bounds: consistent, too large, too small).

## Ownership, cancellation, allocation
No allocation. `rolling_window` uses three caller-owned spans of W entries (ring, sorted
copy, scratch) that must outlive it; `outliers<W>` holds its own, 16 bytes for each
reading.

## Limits and frames
- `outliers<W>`: at least 3 readings; O(W) for each reading. The verdict is in doubles: a
  reading within rounding of the limit can fall on either side of it.
- `outliers` and `creep` stop the program on a configuration that is not `valid()`, a
  forgotten field included.
- `rolling_window`: O(W) per push (binary search and shift) and O(W) expected per MAD
  (quickselect; O(W^2) worst case); intended for W up to a few hundred. Samples need
  |x| < 2^61 (checked).
- `exact_moments`: sums of 2^64 samples of any int64 value fit their 192-bit sums.
- `nis_monitor<N>`: N doubles; recomputes its sum every 4N samples so rounding in the
  sliding sum cannot accumulate.

## Known hazards
- **Hampel on a short window** has a noisy scale: with W = 31 its false alarm rate on
  Gaussian noise is about three times the nominal 0.27% (measured); widen k or W where
  false alarms matter.
- **P-squared is approximate** and poor for very few samples or discontinuous
  distributions; its tests bound the error on smooth ones.
- **A window of accepted samples only never follows a real change.** Push the refused ones
  into the `rolling_window` too: a level that has moved is refused for about half a
  window, and otherwise for good. `outliers` does that itself.
- **A NaN stays.** `cusum`, `p2_quantile`, the weighted moments and `nis_monitor` do not
  check for one: `cusum` gives no alarm after it. Filter it before `add`. `outliers` and
  `creep` count it and leave it out.

## Not supported
Sketches for multiple quantiles (KLL), Page-Hinkley and GLR tests, Bayesian change
points, Ljung-Box and runs tests (host-side analysis).

## Verification
`tests/robust_outliers_test.cpp` (`robust_outliers_test`, 7 cases): `outliers` against
sorting, for windows of 3 to 31 with many ties; the step, numbers that are none, a level
that moved; what `creep` says of a change, with holes in it. Mutation specs:
`tests/mutations.json`.

`tests/robust_test.cpp` (`robust_test`): exact variance against the pairwise-difference
identity; merges equal one pass; slope and correlation of an exact line; weighted
moments against the two-pass formulas at a 1e6 offset; EW tracking of a step; rolling
median, MAD, min and max against brute force for every W from 1 to 33 with many ties and
large jumps; Hampel catching every 20-sigma spike with a bounded false alarm rate and
respecting the MAD floor; P-squared within 0.01 to 0.05 sigma of exact quantiles over
1e5 normal samples; CUSUM's in-control alarm rate and its detection delay for a
1-sigma step (200 trials); NIS gate coverage (5%) and the monitor's verdicts for right,
over-confident and pessimistic noise models, scalar and three-dimensional.

## Benchmarks
`benchmarks/robust_bench.cpp` (`robust_bench`), Clang 20 optimized (linux-clang), not
pinned, under the machine lock, ns for each operation. 5950X: 2026-12-25, AMD Ryzen 9
5950X, 1-minute load 0.97 to 1.26 on 32 threads, `tools/bench/collect.py --runs 5
robust_bench`, fastest median of five. i7: 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), load 1.0 to 1.2, median of 5 per run, fastest of 3 runs.

| Operation | 5950X | i7 |
|---|---|---|
| rolling window of 63: push + median + MAD + Hampel test | 268.1 | 592.2 |
| exact moments add | 1.0 | 2.2 |
| P-squared add | 13.3 | 20.6 |
| CUSUM add | 2.0 | 3.8 |
| `outliers<31>` add | 98.7 | not measured |
| `creep` add | 9.8 | not measured |
