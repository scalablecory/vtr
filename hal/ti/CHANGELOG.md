# Changelog: ti

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `tmp117::thermometer` (`vtr/ti/tmp117_thermometer.hpp`), for a program of tasks:
  `co_await sensor.latest(config)` gives the newest temperature of a sensor that converts
  by itself, which it sets up when it has to. A program that looks now and then needs no
  start. A value that the bus failed to bring comes at the next look. It works on every
  `i2c::controller`. The library now needs `i2c`, `coro`, `time` and `async-io` too.
- Removed: `tmp117::sensor::latest()`, which waited without letting other tasks run. Use
  `thermometer`, or in a program without tasks `configure()`, `data_ready()` and `read()`.
- The guide's board is a whole device: a lamp that warns of heat, with a button for the
  limit. It is lit before all else, goes dark only for a new temperature, and blinks at
  each look. It runs on models through each of its faults, and is a whole program for a
  Raspberry Pi Pico 2 (`pico2_heat_lamp`); it replaces `ti_board.cpp`.
- `tmp117::decode_temperature` also takes the `std::byte`s that `i2c::read_register<2>`
  gives.
- `start_one_shot()`, and so `measure()`, shuts a sensor down that is converting by
  itself, before it starts. A conversion that ended between its two transfers could be
  taken for the new one. It costs two transfers more, for such a sensor alone.
- Changed: a wait looks at once instead of after `poll_us`, and for the last time when its
  bound is over instead of up to two looks later: 140 ms instead of 142 for a conversion
  that never ends.
- The drivers are written with `serial_bus/driver.hpp` (decision 0274).
- The models serve a program's own tasks too, under `i2c::immediate` and `spi::immediate`:
  the guide says so, and `ti_tasks_test` does it. `ti_board.cpp` takes its delay from
  `rp2350::timer_clock`.
- `tmp117`: `measure()` could return an earlier conversion as the new one, and stay one
  behind from then on: at first use, when the part had already converted by itself, or
  after an error had ended a `measure()`. `start_one_shot()` now reads the configuration
  first, which clears Data_Ready; it costs one transfer.
- The guide says where the drivers work today, what the wires need and what neither chip
  can tell. `ti_voltage` refuses a voltage that the DAC cannot give. Hazards: a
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
