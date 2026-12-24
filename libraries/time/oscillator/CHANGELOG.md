# Changelog: oscillator

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A usage guide, `USAGE.md`, and its examples: a watch crystal learned against the
  temperature, a week without a reference, the better of two oscillators, and made-up
  crystals as a test. They replace `oscillator_example.cpp`.
- Hazards named in the README: "A temperature never seen gets an answer all the same",
  "`model` does not check its input".
- Phase 13 (decision 0058): `pps_statistics` (windowed ADEV, MDEV, TDEV and TIE against
  PPS, telemetry export through `reports`), `selector` (the best oscillator per averaging
  time, with hysteresis), `model` (frequency offset, aging and temperature by recursive
  least squares).
