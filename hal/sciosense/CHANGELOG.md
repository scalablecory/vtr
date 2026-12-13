# Changelog: sciosense

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (GPSDO HAT, plan item L7): the AS6500 driver over a `serial-bus`
  endpoint (configuration image, start with read-back, channel reads and bounded drains
  with overrun flags), results decoded by `gpsdo`; a register model, its tests and a fuzz
  target.
