# Changelog: gpsdo

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Phase 8: `temperature_feedforward` (learned in lock, steered in every mode) and
  `efc_calibration` (the EFC gain from two code holds); `discipline::compensated()` and
  `free_frequency()`.

- Experimental: PPS phase from captures, source monitor, disciplining loop with modes and
  holdover bound, steering ledger, OCXO-TCXO ensemble with fault attribution (decision
  0032, proposed).
