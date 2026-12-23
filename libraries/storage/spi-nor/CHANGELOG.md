# Changelog: spi-nor

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- New: serial NOR flash parts over any `spi::device` as a `flash::device` (decision 0218):
  the SFDP reader, the commands, the driver, and a register model of a part for tests.
  Hazards: the README's "Parts that correct errors need 16-byte units", "Success is the
  part's word", "One protection bit makes the whole part read-only", "Four-byte mode stays
  on", "A part that goes away is not noticed by a read", "`clears_write_latch = false`
  removes a check" and "Do not reset a part that may be busy".
