# Changelog: gpsdo

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Phase 8: `temperature_feedforward` (learned in lock, steered in every mode once the
  temperature has moved, as the change since the learning mean; zero priors on the
  temperature coefficients, review NM-1) and
  `efc_calibration` (the EFC gain from two code holds); `discipline::compensated()` and
  `free_frequency()`.
- Phase 8: `pps_phase` bounds the residual's jump since the last accepted edge, so a
  misnumbered edge is refused however long the record (review NM-3); `ensemble`
  reacquires a GNSS step by re-aligning both clocks with the rate and re-opening their
  covariance, and no longer blames the TCXO for it (review NM-12).

- Experimental: PPS phase from captures, source monitor, disciplining loop with modes and
  holdover bound, steering ledger, OCXO-TCXO ensemble with fault attribution (decision
  0032, proposed).
