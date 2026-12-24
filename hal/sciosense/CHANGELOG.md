# Changelog: sciosense

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `USAGE.md`, the usage guide, with three examples whose output is tested (a rangefinder,
  an oscillator against a pulse per second, the faults) and one, the RP2350 side, that is
  compiled for the chip; they replace `sciosense_example.cpp`.
- README: the common sections; two hazards more, "An unused RSTIDX pin counts" and "The
  FIFO's rounds do not pair channels"; what a converter that lost its power looks like.
- The register model is public, for a program's own tests:
  `vtr/sciosense/testing/as6500_model.hpp` (`testing::as6500_model`).

## 0.1.0

- First version (GPSDO HAT, plan item L7): the AS6500 driver over a `serial-bus`
  endpoint (configuration image, start with read-back, channel reads and bounded drains
  with overrun flags), results decoded by `gpsdo`; a register model, its tests and a fuzz
  target.
