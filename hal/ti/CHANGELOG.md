# Changelog: ti

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `tmp117::cfg::eeprom_busy` (configuration bit 12), never used, is removed; the busy bit
  the driver polls is named `tmp117::unlock_eeprom_busy` (unlock register bit 14).

## 0.1.0

- First version (GPSDO HAT, plan item L7): the DAC8830 and TMP117 drivers over
  `serial-bus` endpoints, with register models, tests of every fault the models inject,
  and a fuzz target for the TMP117's register bytes.
