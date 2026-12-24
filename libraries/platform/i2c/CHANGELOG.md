# Changelog: i2c

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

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
