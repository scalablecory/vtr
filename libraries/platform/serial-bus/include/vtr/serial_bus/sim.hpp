// Simulated SPI and I2C controllers for driver tests: byte-level targets (the device
// register models) attached by chip select or address, a simulated clock the models read,
// and faults injected at a chosen transaction and byte: a NAK, a lost bus, a timeout, an
// SPI transfer cut short. Fixed capacity, no allocation: usable in freestanding tests.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/serial_bus/serial_bus.hpp>

namespace vtr::serial_bus::sim {

// Simulated time in microseconds; a serial_bus::delay. Models read now_us().
class clock {
public:
  void wait_us(std::uint32_t us) noexcept {
    now_ += us;
    ++waits_;
    waited_ += us;
  }
  void advance(std::uint64_t us) noexcept { now_ += us; }
  [[nodiscard]] std::uint64_t now_us() const noexcept { return now_; }
  [[nodiscard]] std::uint64_t waits() const noexcept { return waits_; }
  [[nodiscard]] std::uint64_t waited_us() const noexcept { return waited_; }

private:
  std::uint64_t now_ = 0, waits_ = 0, waited_ = 0;
};

// A fault to inject: on the transaction numbered `transaction` (counted from 0 across the
// controller) and every one after it while `count` lasts (0: forever), after `at_byte`
// bytes of it have moved (0: before the first; for I2C the address byte is not counted),
// the controller stops and reports `error`; with `at_byte` past the transaction's last
// byte, every byte moves and then the error comes (a STOP that failed). I2C: nak_address
// at byte 0 is the address refused before the target sees anything; nak_data refuses the
// write half's byte number `at_byte` (the target never takes it); at the read half's
// repeated START a NAK refuses the address, and inside the read half a NAK cannot happen
// (it becomes arbitration). SPI: every error cuts the transfer after `at_byte` bytes, the
// target deselected there (a device that latches on deselect latches what it has).
struct fault {
  std::uint64_t transaction = 0;
  std::size_t at_byte = 0;
  bus_error error = bus_error::fault;
  std::uint64_t count = 1;
};

// The device side of an SPI chip select. select() at chip select asserted (with the
// transfer's configuration, so a model can check the mode it needs), exchange() once per
// byte, deselect() when it is released.
class spi_target {
public:
  virtual void select(const spi_config&) noexcept {}
  virtual std::uint8_t exchange(std::uint8_t /*mosi*/) noexcept { return 0xFF; }
  virtual void deselect() noexcept {}

protected:
  spi_target() = default;
  spi_target(const spi_target&) = default;
  spi_target& operator=(const spi_target&) = default;
  ~spi_target() = default;
};

// The device side of an I2C address. start(read) when addressed (return false to NAK),
// write() per byte written (false to NAK it), read() per byte read, stop() at STOP (also
// after a NAK or a fault).
class i2c_target {
public:
  virtual bool start(bool /*read*/) noexcept { return true; }
  virtual bool write(std::uint8_t) noexcept { return true; }
  virtual std::uint8_t read() noexcept { return 0xFF; }
  virtual void stop() noexcept {}

protected:
  i2c_target() = default;
  i2c_target(const i2c_target&) = default;
  i2c_target& operator=(const i2c_target&) = default;
  ~i2c_target() = default;
};

namespace detail {
class injector {
public:
  void inject(fault f) noexcept { f_ = f, armed_ = true; }
  void clear() noexcept { armed_ = false; }
  [[nodiscard]] std::uint64_t transactions() const noexcept { return n_; }
  [[nodiscard]] std::uint64_t injected() const noexcept { return injected_; }

protected:
  // The fault for this transaction, if one applies; advances the count.
  const fault* begin() noexcept {
    const std::uint64_t n = n_++;
    if (!armed_ || n < f_.transaction)
      return nullptr;
    if (f_.count != 0 && n - f_.transaction >= f_.count) {
      armed_ = false;
      return nullptr;
    }
    ++injected_;
    return &f_;
  }

private:
  fault f_{};
  bool armed_ = false;
  std::uint64_t n_ = 0, injected_ = 0;
};
} // namespace detail

// An SPI controller with up to N chip selects. A chip select with no target reads 0xFF
// (MISO pulled up, nothing driving it).
template <std::size_t N>
class spi_controller : public detail::injector {
public:
  bool attach(unsigned cs, spi_target& t) noexcept {
    if (cs >= N)
      return false;
    t_[cs] = &t;
    return true;
  }
  [[nodiscard]] bus_result<void> transfer(const spi_config& cfg, std::span<const std::uint8_t> w,
                                          std::span<std::uint8_t> r) noexcept {
    const fault* f = begin();
    last_ = cfg;
    spi_target* t = cfg.chip_select < N ? t_[cfg.chip_select] : nullptr;
    if (t != nullptr)
      t->select(cfg);
    std::size_t moved = 0;
    const auto cut = [&] { return f != nullptr && moved >= f->at_byte; };
    for (const std::uint8_t b : w) {
      if (cut())
        break;
      if (t != nullptr)
        (void)t->exchange(b);
      ++moved;
    }
    for (std::size_t i = 0; i < r.size() && !cut(); ++i, ++moved)
      r[i] = t != nullptr ? t->exchange(0x00) : 0xFF;
    if (t != nullptr)
      t->deselect();
    if (f != nullptr)
      return std::unexpected(f->error);
    bytes_ += moved;
    return {};
  }
  [[nodiscard]] const spi_config& last_config() const noexcept { return last_; }
  [[nodiscard]] std::uint64_t bytes() const noexcept { return bytes_; }

private:
  std::array<spi_target*, N> t_{};
  spi_config last_{};
  std::uint64_t bytes_ = 0;
};

// An I2C controller with up to N targets. An address nobody answers is NAKed.
template <std::size_t N>
class i2c_controller : public detail::injector {
public:
  bool attach(std::uint8_t addr, i2c_target& t) noexcept {
    for (auto& s : t_)
      if (s.t == nullptr || s.addr == addr) {
        s = {addr, &t};
        return true;
      }
    return false;
  }
  [[nodiscard]] bus_result<void> write_read(std::uint8_t addr, std::span<const std::uint8_t> w,
                                            std::span<std::uint8_t> r) noexcept {
    const fault* f = begin();
    i2c_target* t = find(addr);
    if (t == nullptr)
      return std::unexpected(bus_error::nak_address);
    // An injected address NAK at byte 0 never reaches the target.
    if (f != nullptr && f->error == bus_error::nak_address && f->at_byte == 0)
      return std::unexpected(bus_error::nak_address);
    std::size_t moved = 0;
    const auto stop_with = [&](bus_error e) -> bus_result<void> {
      t->stop();
      return std::unexpected(e);
    };
    const auto cut = [&] { return f != nullptr && moved >= f->at_byte; };
    // A NAK cannot happen while the controller reads: there it is a lost bus.
    const auto reading = [&] {
      return f->error == bus_error::nak_data || f->error == bus_error::nak_address
                 ? bus_error::arbitration
                 : f->error;
    };
    if (!w.empty() || r.empty()) {
      if (!t->start(false))
        return stop_with(bus_error::nak_address);
      for (const std::uint8_t b : w) {
        if (cut()) // the byte is refused (or the bus lost) before the target takes it
          return stop_with(f->error == bus_error::nak_address ? bus_error::nak_data : f->error);
        if (!t->write(b))
          return stop_with(bus_error::nak_data);
        ++moved;
      }
    }
    if (!r.empty()) {
      if (cut()) // at the repeated START: the address with read is refused
        return stop_with(f->error == bus_error::nak_data ? bus_error::nak_address : f->error);
      if (!t->start(true))
        return stop_with(bus_error::nak_address);
      for (std::size_t i = 0; i < r.size(); ++i, ++moved) {
        if (cut())
          return stop_with(reading());
        r[i] = t->read();
      }
    }
    if (f != nullptr) // past the last byte: every byte moved, the STOP failed
      return stop_with(reading());
    t->stop();
    bytes_ += moved;
    return {};
  }
  [[nodiscard]] std::uint64_t bytes() const noexcept { return bytes_; }

private:
  i2c_target* find(std::uint8_t addr) const noexcept {
    for (const auto& s : t_)
      if (s.t != nullptr && s.addr == addr)
        return s.t;
    return nullptr;
  }
  struct slot {
    std::uint8_t addr = 0;
    i2c_target* t = nullptr;
  };
  std::array<slot, N> t_{};
  std::uint64_t bytes_ = 0;
};

} // namespace vtr::serial_bus::sim
