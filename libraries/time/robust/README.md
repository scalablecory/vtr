# robust

Status: experimental (0.1.0). Decision 0032.

Streaming statistics for measurement filtering and integrity monitoring of clock sources.
Each statistic takes one sample at a time in bounded memory, and the integer ones are
exact. Header-only.

- exact and weighted moments, mergeable across sources;
- a sliding window with median, MAD and Hampel outlier rejection;
- one streaming quantile in constant memory;
- CUSUM change detection;
- Kalman filter consistency (normalized innovation squared).

Example: `examples/screen_samples.cpp` (Hampel outlier rejection, exact moments and a
CUSUM that finds a small step).

Untrusted input: none (measurement values, not bytes; rejecting bad values is the
library's purpose, and its tests feed it outliers and steps)
Footprint gate: `robust_footprint`

## Files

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

## Not supported
Sketches for multiple quantiles (KLL), Page-Hinkley and GLR tests, Bayesian change
points, Ljung-Box and runs tests (host-side analysis), rolling windows over doubles.

## Ownership, cancellation, allocation
No allocation. `rolling_window` uses three caller-owned spans of W entries (ring, sorted
copy, scratch) that must outlive it.

## Limits and frames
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

## Verification
`tests/robust_test.cpp` (`robust_test`): exact variance against the pairwise-difference
identity; merges equal one pass; slope and correlation of an exact line; weighted
moments against the two-pass formulas at a 1e6 offset; EW tracking of a step; rolling
median, MAD, min and max against brute force for every W from 1 to 33 with many ties and
large jumps; Hampel catching every 20-sigma spike with a bounded false alarm rate and
respecting the MAD floor; P-squared within 0.01 to 0.05 sigma of exact quantiles over
1e5 normal samples; CUSUM's in-control alarm rate and its detection delay for a
1-sigma step (200 trials); NIS gate coverage (5%) and the monitor's verdicts for right,
over-confident and pessimistic noise models, scalar and three-dimensional.

## Performance
`benchmarks/robust_bench.cpp` (`robust_bench`). 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not
pinned, under the machine lock at a load average of 1.0 to 1.2:

| Operation | ns/op |
|---|---|
| rolling window of 63: push + median + MAD + Hampel test | 592.2 |
| exact moments add | 2.2 |
| P-squared add | 20.6 |
| CUSUM add | 3.8 |
