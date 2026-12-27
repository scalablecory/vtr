# Changelog: stability

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0 (unreleased)

- The examples fail when a full disk does not take their output, and `stability_three`
  when a line is not three numbers, where it drew the lines before.
- `steadiness<Longest>`: the Allan deviation from offsets, with holes, over 1, 10, 100,
  ... readings, each with the range that holds the true value 19 times in 20.
  `left_alone`: the same for how far a clock is off without its reference (decision 0249).
- `holdover::reset(history)`, and `holdover` answers `history_too_small` where its window
  and a horizon do not fit into the history. It answered `too_few_samples` for ever, or,
  when exactly one sample was missing, gave the result of a single trial.
  `update(history, usable)` leaves trials out.
- A `history<0>` takes 8 bytes for each sample, as its comments said; it took 16.
  Usage guide unchanged: it says 8 already.
- `describe(error)`: each error in words, for the person who runs the program.
- Fixed in `wide`: `gcodev<K, 64>` and `gcodev<K, 128>` did not see their sum overflow and
  gave a wrong covariance, of the wrong sign at first. With `gcodev<1, 128>` and phases
  that alternate between 0 and 2^62 in both series, the second term did it; with 64 bits,
  phases of 0 and 2^30. The default, 256 bits, cannot overflow so (it would take more than
  2^120 terms), and `holdover`'s sum of squares overflows before its sum, and was
  reported.
- A usage guide, `USAGE.md`, and its examples: a day's record, three clocks told apart,
  the loss of a reference, clocks whose answer is known. They replace `adev_report.cpp`.
- Hazards named in the README: "An estimator does not see that its history was cleared",
  "A `holdover` does not say that its history is too small", "A steered clock's record
  flatters its holdover".
- Fixed: `edf_avar` divided by zero for 3 points of random-walk FM; it returns 0 (too few
  points).
- The telemetry gauges' `_m<N>` names are written with `charconv::format_integer`:
  `stability` depends on `charconv`.
- gpsdo-hat L4: `n_cornered_hat`, each clock's variance from every pair of the clocks
  marked (least squares; three marked is the three-cornered hat).

- Phase 13: `windowed.hpp`, sliding-window ADEV, MDEV, TDEV and TIE (any streaming
  kernel), exact over the window at every sample; estimators expose `factors`, and
  `deviation_report` takes any estimator that does (the windowed ones included).
- Phase 13 (carried from phase 8): `edf_totvar`, `edf_mtotvar` (also TTOT),
  `edf_htotvar` and `edf_theo1`, and the bias factors `mtotvar_bias` and
  `htotvar_bias`, made from the exact EDF and expectations of each estimator's
  quadratic form (`tests/edf_reference.py`; decision 0057) and checked against them off
  the fitting grids and against simulation (`total_edf_test`). TheoBR has no EDF (its
  spread, simulated, is much wider than Theo1's).

- M3 review: `edf_greenhall` past 4096 correlated lags sums in graded blocks (O(log m),
  within 0.05% of the full sum; M3T-13); its flicker-PM convention is stated and checked
  against SP 1065 (M3T-5); the telemetry header says its gauges are not for
  `telemetry::accumulate` (M3T-11).
- M3 review: `avar`, `hvar`, `mtotvar`, `ttotvar` and `htotvar` refuse an m larger than
  the record before forming 2m or 3m, which wrapped for huge m (M3T-3).
- Phase 8: `edf_greenhall` (Greenhall and Riley 2003) for overlapping AVAR, MVAR/TVAR
  and HVAR, all power-law noises, exact for point-sampled phase; `totvar_bias` (SP 1065's
  factors, checked against simulation; no MTOT factor, since the recalled constants
  failed that check); `deviation_report`,
  the telemetry export of a streaming estimator (depends on `telemetry`).
- Phase 8, from review NM-9, NM-10 and NM-13: the streaming estimators, `davar`, `gcodev`
  and `mtie` report `history_too_small` for a factor wider than the ring (they said
  `too_few_samples` forever); `edf_greenhall` gives white PM's exact EDF on records of
  at most d m terms instead of 0; the TOTVAR flicker-FM factor is tested where it is
  resolved (m / N = 0.375: measured 0.790, SP 1065 0.820).
- Experimental: exact integer time-stability estimators (decision 0031, proposed).
  Streaming ADEV, HDEV, MDEV, TDEV, PDEV, TIE rms, MTIE, GCODEV and DAVAR over a shared
  ring of samples and running sums; batch AVAR, HVAR, TOTVAR, MTOTVAR, TTOTVAR, HTOTVAR,
  Theo1, TheoBR and TheoH; holdover simulation (streaming statistics and one-loss
  trajectories, orders 1 and 2); exact `ratio` results with double and fixed-point
  conversions.
