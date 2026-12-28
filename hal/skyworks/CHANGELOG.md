# Changelog: skyworks

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed: `wait_ready` and `wait_lock` look for the last time when their bound is over,
  20 ms and 500 ms, instead of up to two looks later. They are written with
  `serial_bus/driver.hpp` (decision 0274).
- A chip that lost its power is noticed: `set_offset`, `set_numerator`, `write_numerator`,
  `check_dco` and `dco::open` look first, with the new `synth::check_running`, and give
  `restarted`. Before, a step reported success and its bytes went to other registers. A
  step takes 8 transactions instead of 2. `write_numerator` before `identify` is
  `sequence`. A program that takes the steps of the start one by one has to end with
  `clear_sticky`. Hazards: "A chip that lost its power is noticed by the next step, not at
  once" and "Steps of your own end with `clear_sticky`".
- The registers and the plain types are in `si534x_registers.hpp`, and `dco` in
  `si534x_dco.hpp`; `si534x.hpp` includes both.
- `USAGE.md`, the usage guide, with five examples whose output is tested (a clock trimmed,
  its edges moved, started from a loop, a lost supply, the faults) and one, the RP2350
  side, that is compiled for the chip; they replace `skyworks_example.cpp`.
- README: the common sections; two hazards more, "`dco::open` takes the divider as it finds
  it" and "The board can keep the outputs off".
- In the register model, `power_on()` leaves the sticky SYSINCAL and LOL up, and with
  `nvm_plan` the chip locks by itself afterwards.
- The register model keeps its identity registers (0x0002 to 0x0005) when they are written.
- The register model is public, for a program's own tests:
  `vtr/skyworks/testing/si5340_model.hpp` (`testing::si5340_model`).

## 0.1.0

- First version (GPSDO HAT, plan item L7): the Si534x driver over a `serial-bus`
  endpoint (bring-up with IO_VDD_SEL, preamble, register list and postamble; status;
  phase-continuous DCO steps through an N divider's numerator); a register model of the
  Si5340, its tests and a fuzz target.
