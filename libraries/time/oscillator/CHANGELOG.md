# Changelog: oscillator

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Phase 13 (decision 0049): `pps_statistics` (windowed ADEV, MDEV, TDEV and TIE against
  PPS, telemetry export through `reports`), `selector` (the best oscillator per averaging
  time, with hysteresis), `model` (frequency offset, aging and temperature by recursive
  least squares).
