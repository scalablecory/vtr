# Changelog: serial-bus

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (GPSDO HAT, plan item L7): SPI and I2C controller, binding and endpoint
  concepts (decision 0036, "Buses"), `bus_error` and `device_error`, the `delay` concept,
  and simulated controllers with byte-level targets, a simulated clock and fault
  injection for driver tests.
