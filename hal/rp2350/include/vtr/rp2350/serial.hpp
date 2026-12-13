// What the SPI and I2C masters report and take, in the shapes of the GPSDO HAT drivers'
// bus interface (`vtr::serial_bus` in libraries/platform/serial-bus, on the ghat-drivers
// branch): the same enumerators in the same order, the same configuration fields, the
// same member signatures. This library does not depend on serial-bus (it is not on this
// branch); the composition adapts with
//     static_cast<serial_bus::bus_error>(e)   and   rp2350::spi_config{c.chip_select,
//     static_cast<rp2350::spi_mode>(c.mode), c.max_hz}
// (tests/spi_test.cpp pins the enumerators' values this relies on).
#pragma once

#include <cstdint>
#include <expected>

namespace vtr::rp2350 {

enum class bus_error : std::uint8_t {
  nak_address, // I2C: no device acknowledged its address
  nak_data,    // I2C: the device did not acknowledge a data byte
  arbitration, // I2C: another master won the bus
  timeout,     // the controller did not finish within its bound (a stuck clock)
  fault,       // any other failure: a bad request (a chip select past the last, a rate
               // the divider cannot reach), data lost to an overrun
};

template <class T>
using bus_result = std::expected<T, bus_error>;

// CPOL (SPO) and CPHA (SPH): mode0 = 0/0, mode1 = 0/1, mode2 = 1/0, mode3 = 1/1.
enum class spi_mode : std::uint8_t { mode0, mode1, mode2, mode3 };

struct spi_config {
  unsigned chip_select = 0;
  spi_mode mode = spi_mode::mode0;
  std::uint32_t max_hz = 0; // the device's limit; 0 is refused (a device states its own)
  friend constexpr bool operator==(const spi_config&, const spi_config&) = default;
};

} // namespace vtr::rp2350
