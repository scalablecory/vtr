# Changelog: sciosense

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The driver returns the bus's errors as they come, now that `serial-bus` has one error
  type (decision 0274).
  Usage guide unchanged: no call or answer of the driver changed.
- Changed: a burst of 24 zero bytes ends a `drain` with `wrong_id` and gives no edge. A
  MISO that is held low was read as edges at index 0 on all four channels, to the bound of
  the rounds. `lost_bursts` counts it.
- `tdc::check` reads the configuration back: `restarted` when the converter lost it,
  `wrong_id` when nothing drives MISO.
- `USAGE.md`, the usage guide, with three examples whose output is tested (a rangefinder,
  an oscillator against a pulse per second, the faults) and one, the RP2350 side, that is
  compiled for the chip; they replace `sciosense_example.cpp`.
- README: the common sections; three hazards more, "An unused RSTIDX pin counts", "The
  FIFO's rounds do not pair channels" and "Four edges at index 0 and time 0 are taken for
  a short circuit"; what a converter that lost its power looks like.
- The register model is public, for a program's own tests:
  `vtr/sciosense/testing/as6500_model.hpp` (`testing::as6500_model`).

## 0.1.0

- First version (GPSDO HAT, plan item L7): the AS6500 driver over a `serial-bus`
  endpoint (configuration image, start with read-back, channel reads and bounded drains
  with overrun flags), results decoded by `gpsdo`; a register model, its tests and a fuzz
  target.
