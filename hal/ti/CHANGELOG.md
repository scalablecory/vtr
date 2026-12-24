# Changelog: ti

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `USAGE.md`, the usage guide, with four examples whose output is tested and one, the
  RP2350 side, that is compiled for the chip; they replace `ti_example.cpp`.
- `tmp117::cfg::eeprom_busy` (configuration bit 12), never used, is removed; the busy bit
  the driver polls is named `tmp117::unlock_eeprom_busy` (unlock register bit 14).
- `tmp117::config::valid()`: refuses a cycle over 7 and a mode or averaging past its
  enumerators; `configure` refuses an invalid config with `out_of_range` before the bus
  (an averaging of 4 had been masked to 0 and written).
- The register models are `tests/dac8830_model.hpp` (`model::dac8830_model`) and
  `tests/tmp117_model.hpp` (`model::tmp117_model`), one per part; tests/models.hpp is
  gone (the GPSDO HAT's twin includes the new names).
- README: the `Names:` line and the fixed headings; mutations in `tests/mutations.json`.

## 0.1.0

- First version (GPSDO HAT, plan item L7): the DAC8830 and TMP117 drivers over
  `serial-bus` endpoints, with register models, tests of every fault the models inject,
  and a fuzz target for the TMP117's register bytes.
