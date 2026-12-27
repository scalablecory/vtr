# Changelog: i2c

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Known hazards (README): `arbitration_lost` leaves the transaction undone or partly done.
- `vtr/i2c/immediate.hpp`: `immediate` makes a controller for tasks out of a driver that
  waits for its bus, such as the RP2350's or `serial-bus`'s simulated one (decision 0243).
- The guide gives the Pi 3's controller its two wires, so that a short is `bus_stuck`.
- `vtr/i2c/chip.hpp`: `chip_at` gives a chip that takes its buffers from a pool,
  `read_register<N>` and `write_register` ask it in one line each, and `when_ready` asks
  again while it is busy (decision 0243).
- New errors: `late`, when the program came too late to go on with a transaction (the Pi
  3's controller gave `fault`), and `timed_out`, from `io::within`. Breaking for a `switch`
  over all values. The text of `arbitration_lost` names a line that is held low.
- The simulator's `fail_next` takes `late`, and sends a STOP after every error but
  `timeout`.
- The guide's programs are written with these, and with `exec::run`.
- `describe(error)`: what happened and what to look at, for the person who runs the
  program.
- `USAGE.md`, the usage guide, on examples that replace the one that only called the API:
  three rooms' temperatures, a count kept in an EEPROM with its faults, and the same count
  on a Raspberry Pi 3, which QEMU boots. The README has the common sections. It says what a
  `fault` of the Pi's controller can mean, and allows STOP and START for its EEPROM.

## 0.1.0

- First version (phase 13f, decision 0088): 7- and 10-bit addresses, multi-segment
  transactions with repeated STARTs over one lease, errors for NACK of address and data,
  arbitration loss, clock-stretch timeout and a stuck bus, the device and controller
  concepts, a simulated controller with faults, and the contract suite.
- Known hazards: a write NACKed mid-message has changed the device; arbitration loss
  leaves the transaction partly done.
