// The SPI and I2C masters' types are the HAT drivers' bus interface (`vtr::serial_bus`,
// libraries/platform/serial-bus), so spi_master satisfies serial_bus::spi_controller and
// a driver takes it as is. These are the names under vtr::rp2350.
#pragma once

#include <vtr/serial_bus/serial_bus.hpp>

namespace vtr::rp2350 {

using serial_bus::bus_error;
using serial_bus::bus_result;
using serial_bus::spi_config; // max_hz 0 is refused: a device states its own limit
using serial_bus::spi_mode;

} // namespace vtr::rp2350
