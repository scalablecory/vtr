# Changelog: stability

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: exact integer time-stability estimators (decision 0031, proposed).
  Streaming ADEV, HDEV, MDEV, TDEV, PDEV, TIE rms, MTIE, GCODEV and DAVAR over a shared
  ring of samples and running sums; batch AVAR, HVAR, TOTVAR, MTOTVAR, TTOTVAR, HTOTVAR,
  Theo1, TheoBR and TheoH; holdover simulation (streaming statistics and one-loss
  trajectories, orders 1 and 2); exact `ratio` results with double and fixed-point
  conversions.
