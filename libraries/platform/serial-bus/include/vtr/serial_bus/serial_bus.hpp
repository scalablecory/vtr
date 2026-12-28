// SPI and I2C as drivers see them (decision 0036, "Buses"): a controller serializes the
// devices on one bus; a device binding owns its chip select or address and its
// configuration, and is what a device driver holds. Selection is static: a driver is a
// template over an endpoint concept, so a board's controller (the RP2350's, later) and the
// register models of the tests (sim.hpp) plug in alike, and an unselected bus adds nothing.
//
//   device_error        how a call failed: the transfer (a NAK, a lost or stuck bus, a
//                       timeout), or the device (wrong identity, a read-back that differs,
//                       never ready, ...); `bus_error` is the same type, in a controller
//   spi_controller      transfer(config, write, read): one chip-select assertion
//   spi_device<C>       a binding: one chip select, mode and clock on a controller
//   spi_endpoint        what an SPI driver takes: transfer(write, read)
//   i2c_controller      write_read(address, write, read): one transaction
//   i2c_device<C>       a binding: one 7-bit address on a controller
//   i2c_endpoint        what an I2C driver takes: write_read, write, read
//   delay               wait_us(n): how a driver waits for a device; every wait a driver
//                       makes on a device is a bounded number of these
//
// A driver is written with driver.hpp: registers, bounded waits, an address in front of data.
#pragma once

#include <concepts>
#include <cstdint>
#include <expected>
#include <span>

namespace vtr::serial_bus {

// How a call to a device failed. The first five are what a bus's controller reports, and it
// reports nothing else; a driver passes them on as they are and adds what the device does.
enum class device_error : std::uint8_t {
  nak_address,   // I2C: nothing acknowledged the address (no device, or one busy and silent)
  nak_data,      // I2C: the device refused a byte written to it
  arbitration,   // I2C: arbitration lost, or a line held low (a stuck bus)
  timeout,       // the controller did not finish within its own bound (clock stretching, DMA)
  fault,         // any other controller failure (an SPI transfer that did not complete)
  wrong_id,      // the device answered as another part (an identity register, or a
                 // configuration that reads back as all zeros or all ones: nothing there)
  verify_failed, // a register read back other than it was written
  not_ready,     // the device did not become ready within the driver's bound
  empty,         // nothing to read (an empty FIFO)
  bad_value,     // the device reported a value it never reports
  unsupported,   // the device cannot do what was asked (an integer-only divider)
  out_of_range,  // an argument outside what the device accepts; nothing was sent
  sequence,      // called out of the order the device needs (a register list before the
                 // preamble); nothing was sent
  restarted,     // the device has started anew since the driver set it up (its power was
                 // gone): its settings are lost, and it has to be started again
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(device_error why) noexcept {
  switch (why) {
  case device_error::nak_address:
    return "nobody answers at this address: check the wiring and the address pins";
  case device_error::nak_data:
    return "the device refused a byte that was written to it";
  case device_error::arbitration:
    return "another controller took the bus, or a line is held low: look for a short, a missing "
           "pull-up or a stuck device";
  case device_error::timeout:
    return "the transfer did not finish in time: on I2C, a device may hold the clock line";
  case device_error::fault:
    return "the bus controller failed";
  case device_error::wrong_id:
    return "another part answers here, or nothing is connected: check the wiring";
  case device_error::verify_failed:
    return "the device did not keep what was written to it";
  case device_error::not_ready:
    return "the device did not get ready in time";
  case device_error::empty:
    return "the device has nothing to read yet";
  case device_error::bad_value:
    return "the device gave a value that it never gives: check the wiring";
  case device_error::unsupported:
    return "this device cannot do that";
  case device_error::out_of_range:
    return "the device does not accept this value";
  case device_error::sequence:
    return "the device needs another step before this one";
  case device_error::restarted:
    return "the device lost its settings: start it again";
  }
  return "unknown error";
}

template <class T>
using result = std::expected<T, device_error>;

// The same two under the names that a controller uses, which reports the first five alone.
using bus_error = device_error;
template <class T>
using bus_result = result<T>;

// Whether `why` is one that a controller reports: the transfer failed, and not the device.
constexpr bool is_bus_error(device_error why) noexcept {
  return static_cast<std::uint8_t>(why) <= static_cast<std::uint8_t>(device_error::fault);
}

// --- SPI --------------------------------------------------------------------------------

// CPOL (bit 1) and CPHA (bit 0), as numbered by Motorola.
enum class spi_mode : std::uint8_t { mode0 = 0, mode1 = 1, mode2 = 2, mode3 = 3 };

struct spi_config {
  unsigned chip_select = 0; // the controller's numbering
  spi_mode mode = spi_mode::mode0;
  std::uint32_t max_hz = 0; // the device's limit; the controller may run slower
  friend constexpr bool operator==(const spi_config&, const spi_config&) = default;
};

// One transfer: chip select asserted, `write` clocked out (what arrives meanwhile is
// discarded), then read.size() bytes clocked in while 0x00 goes out, chip select
// released. Either span may be empty. The chip select is released between two transfers,
// so a device that needs a select pulse per command (the AS6500) sees one per call.
// Full duplex (keeping the bytes that arrive during `write`) is not offered.
template <class C>
concept spi_controller = requires(C& c, const spi_config& cfg, std::span<const std::uint8_t> w,
                                  std::span<std::uint8_t> r) {
  { c.transfer(cfg, w, r) } noexcept -> std::same_as<bus_result<void>>;
};

template <class D>
concept spi_endpoint = requires(D& d, std::span<const std::uint8_t> w, std::span<std::uint8_t> r) {
  { d.transfer(w, r) } noexcept -> std::same_as<bus_result<void>>;
};

template <spi_controller C>
class spi_device {
public:
  constexpr spi_device(C& c, spi_config cfg) noexcept : c_(&c), cfg_(cfg) {}
  [[nodiscard]] bus_result<void> transfer(std::span<const std::uint8_t> w,
                                          std::span<std::uint8_t> r) noexcept {
    return c_->transfer(cfg_, w, r);
  }
  [[nodiscard]] constexpr const spi_config& config() const noexcept { return cfg_; }

private:
  C* c_;
  spi_config cfg_;
};

// --- I2C --------------------------------------------------------------------------------

// One transaction with a 7-bit address: START, the address with write, `write`, then (if
// read is not empty) a repeated START, the address with read, read.size() bytes (the last
// one not acknowledged), STOP. With `write` empty only the read half happens; with `read`
// empty only the write half. A NAK of the address or of a written byte ends the
// transaction with a STOP and the matching error. With both empty nothing is asked: not every
// block can send an address alone (RP2350 answers `fault`), so probe() reads a byte.
//
// A device that was interrupted while it sent a 0 holds SDA low. A controller that can move
// its lines frees such a bus itself, before it answers `arbitration` or `timeout`, and the
// next transaction finds it free. A transaction is never repeated by the controller: the
// driver knows whether what was interrupted may be sent again.
template <class C>
concept i2c_controller =
    requires(C& c, std::uint8_t addr, std::span<const std::uint8_t> w, std::span<std::uint8_t> r) {
      { c.write_read(addr, w, r) } noexcept -> std::same_as<bus_result<void>>;
    };

template <class D>
concept i2c_endpoint = requires(D& d, std::span<const std::uint8_t> w, std::span<std::uint8_t> r) {
  { d.write_read(w, r) } noexcept -> std::same_as<bus_result<void>>;
  { d.write(w) } noexcept -> std::same_as<bus_result<void>>;
  { d.read(r) } noexcept -> std::same_as<bus_result<void>>;
};

template <i2c_controller C>
class i2c_device {
public:
  // `address` is the 7-bit address (0x08 to 0x77; the reserved ones are the caller's).
  constexpr i2c_device(C& c, std::uint8_t address) noexcept : c_(&c), addr_(address) {}
  [[nodiscard]] bus_result<void> write_read(std::span<const std::uint8_t> w,
                                            std::span<std::uint8_t> r) noexcept {
    return c_->write_read(addr_, w, r);
  }
  [[nodiscard]] bus_result<void> write(std::span<const std::uint8_t> w) noexcept {
    return c_->write_read(addr_, w, {});
  }
  [[nodiscard]] bus_result<void> read(std::span<std::uint8_t> r) noexcept {
    return c_->write_read(addr_, {}, r);
  }
  [[nodiscard]] constexpr std::uint8_t address() const noexcept { return addr_; }

private:
  C* c_;
  std::uint8_t addr_;
};

// --- waiting ----------------------------------------------------------------------------

// Waits at least `us` microseconds. On a board, a timer busy-wait for the short waits the
// drivers make (100 us to 2 ms) or a cooperative sleep; in the tests, a simulated clock the
// device models read. A driver's long waits (the Si534x's 300 ms) are split so a caller
// that cannot block may do them itself (see each driver).
template <class D>
concept delay = requires(D& d, std::uint32_t us) {
  { d.wait_us(us) } noexcept;
};

} // namespace vtr::serial_bus
