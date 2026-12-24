# Changelog: skyworks

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `USAGE.md`, the usage guide, with four examples whose output is tested (a clock trimmed,
  its edges moved, started from a loop, the faults) and one, the RP2350 side, that is
  compiled for the chip; they replace `skyworks_example.cpp`.
- README: the common sections; three hazards more, "A chip that lost its power answers as
  before", "`dco::open` takes the divider as it finds it" and "The board can keep the outputs
  off".
- The register model keeps its identity registers (0x0002 to 0x0005) when they are written.
- The register model is public, for a program's own tests:
  `vtr/skyworks/testing/si5340_model.hpp` (`testing::si5340_model`).

## 0.1.0

- First version (GPSDO HAT, plan item L7): the Si534x driver over a `serial-bus`
  endpoint (bring-up with IO_VDD_SEL, preamble, register list and postamble; status;
  phase-continuous DCO steps through an N divider's numerator); a register model of the
  Si5340, its tests and a fuzz target.
