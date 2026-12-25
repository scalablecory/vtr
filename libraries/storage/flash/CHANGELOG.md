# Changelog: flash

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0

- New: `memory_config::unspecified`. With `unspecified_reads::settle_at_start` a half
  written unit keeps its value until the next `power_on()`, as a real cell may, and takes
  another one then. A program that reads twice to see whether its data are sound passes
  with the default and fails with this.
- New: `geometry::page`, the page that a power cut can damage, or 0 when a device does not
  know it. A program that spreads its data over pages can refuse a wrong size.
- New: `memory_config::unspecified_fails`. Half of the reads of what a cut damaged then
  fail, as on a part that checks its cells.
- Usage guide unchanged: the two are for a library that keeps data, as `kept` does.
- A usage guide, `USAGE.md`: a thermostat's settings and a lift's log that survive a power
  cut, and the test of it. They take blank erase units and their own, and refuse a chip
  that holds something else. Its examples replace `flash_example`.
- New: the `flash::device` concept for raw flash with its geometry and request checks,
  the contract suite its implementations run, and `memory_device`, a device in memory
  with power cuts, a part that fails or stays busy, and its users' mistakes counted
  (decision 0218). Hazards: the README's "A cut may reach past the operation", "Erased
  is not the same as reads 0xFF" and "Success is the part's word".
