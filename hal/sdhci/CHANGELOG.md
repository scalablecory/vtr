# Changelog: sdhci

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13b, decision 0080): an SD Host Controller (versions 2 and 3) as
  an `sd::host_controller`, programmed I/O, 32-bit register accesses only (the BCM2835's
  Arasan block): reset, power, clock divider, bus width, commands with every response
  type, block reads and writes through the data port, error mapping with CMD and DAT
  line resets, cancellation, card detect or none; a register model for tests.
