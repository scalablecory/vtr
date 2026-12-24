# Changelog: ti

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The guide says where the drivers work today, what the wires need and what neither chip
  can tell. `ti_voltage` refuses a voltage below 0 or that is no number. Hazards: a
  DAC8830 that is not there takes every write; a TMP117 that lost its power for a moment
  converts with the EEPROM's settings again; neither driver has met its part.
- The guide's faults are told with `serial_bus`'s `describe`; no code of its own for it.
- `USAGE.md`, the usage guide, with four examples whose output is tested and one, the
  RP2350 side, that is compiled for the chip; they replace `ti_example.cpp`.
- `tmp117::cfg::eeprom_busy` (configuration bit 12), never used, is removed; the busy bit
  the driver polls is named `tmp117::unlock_eeprom_busy` (unlock register bit 14).
- `tmp117::config::valid()`: refuses a cycle over 7 and a mode or averaging past its
  enumerators; `configure` refuses an invalid config with `out_of_range` before the bus
  (an averaging of 4 had been masked to 0 and written).
- The register models are public, one per part, for a program's own tests:
  `vtr/ti/testing/dac8830_model.hpp` (`testing::dac8830_model`) and
  `vtr/ti/testing/tmp117_model.hpp` (`testing::tmp117_model`). tests/models.hpp is gone.
- README: the `Names:` line and the fixed headings; mutations in `tests/mutations.json`.

## 0.1.0

- First version (GPSDO HAT, plan item L7): the DAC8830 and TMP117 drivers over
  `serial-bus` endpoints, with register models, tests of every fault the models inject,
  and a fuzz target for the TMP117's register bytes.
