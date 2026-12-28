# Changelog: serial-bus

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `driver.hpp`, what the driver of a chip is written with: `register_of`, `read_register`,
  `write_register`, `read_registers`, `bytes`, `write` for an address in front of data,
  `probe`, `when_ready` and `wait_until` (decision 0274). Known hazards: a half-written
  register; `when_ready` around a command and its answer.
- `pin_spi.hpp`: an SPI controller made of ordinary pins, in all four modes.
- Breaking: one error type. `bus_error` is another name of `device_error`, whose first
  five values it always had, and `bus_result` of `result`; `to_device_error` is gone,
  since a driver returns the bus's error as it is. A `switch` over a `bus_error` now has
  to have a `default`.
- Breaking: the transfers of `spi_device`, `i2c_device` and the simulated controllers are
  `[[nodiscard]]`: a dropped result is a compiler warning.
- `device_error::restarted`, a new last value: the device has started anew since its driver
  set it up, and its settings are lost.
- `describe(error)` for `bus_error` and `device_error`: what happened and what to look at,
  for the person who runs the program.
- `USAGE.md`, the usage guide, on five examples that replace the one that only called the
  API: a clock chip read, a bus scanned, an EEPROM's driver with its faults, an oven's
  thermocouple, and an SPI controller made of four pins. The README has the common
  sections.

## 0.1.0

- First version (GPSDO HAT, plan item L7): SPI and I2C controller, binding and endpoint
  concepts (decision 0036, "Buses"), `bus_error` and `device_error`, the `delay` concept,
  and simulated controllers with byte-level targets, a simulated clock and fault
  injection for driver tests.
