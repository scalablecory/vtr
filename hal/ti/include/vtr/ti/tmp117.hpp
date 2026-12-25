// The TI TMP117 digital temperature sensor on I2C (datasheet SNOSD82D): 16-bit registers
// behind an 8-bit pointer, MSB first; the result in two's complement, 7.8125 m°C per LSB.
//
//   probe            Device_ID (0x0F) must read 0x117 in its low 12 bits (wrong_id
//                    otherwise); then waits, bounded, for EEPROM_Busy to clear (the POR
//                    load takes about 1.5 ms, and writes made during it are ignored)
//   configure        mode (continuous or shutdown), conversion cycle, averaging; written
//                    and read back (verify_failed if the writable bits differ); a config
//                    that is not valid() is out_of_range, before the bus
//   start_one_shot   clears Data_Ready, then one conversion, after which the sensor shuts
//                    down
//   data_ready       Data_Ready (configuration bit 13; reading the register clears it)
//   read             the temperature register; refuses the reset value 0x8000 (-256 °C:
//                    no conversion has finished) and anything outside -60 to +160 °C
//   measure          start_one_shot, wait for Data_Ready (bounded), read
//   soft_reset       configuration bit 1; waits 2 ms and for the EEPROM load (bounded)
//
// Every wait is a bounded number of delay::wait_us calls: `timing::poll_us` apart, at most
// what the datasheet's worst case allows plus two polls. The registers this driver never
// writes: the limits, the EEPROM and its unlock register (so it never programs the
// EEPROM), and the offset.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/serial_bus/serial_bus.hpp>

namespace vtr::ti::tmp117 {

namespace reg {
inline constexpr std::uint8_t temperature = 0x00;
inline constexpr std::uint8_t configuration = 0x01;
inline constexpr std::uint8_t high_limit = 0x02;
inline constexpr std::uint8_t low_limit = 0x03;
inline constexpr std::uint8_t eeprom_unlock = 0x04;
inline constexpr std::uint8_t offset = 0x07;
inline constexpr std::uint8_t device_id = 0x0F;
} // namespace reg

// EEPROM_Busy, bit 14 of reg::eeprom_unlock (SNOSD82D): set while the EEPROM is programmed
// or loaded after power-on. testing/tmp117_model.hpp sets the same bit.
inline constexpr std::uint16_t unlock_eeprom_busy = 1u << 14;

namespace cfg {
inline constexpr std::uint16_t high_alert = 1u << 15;
inline constexpr std::uint16_t low_alert = 1u << 14;
inline constexpr std::uint16_t data_ready = 1u << 13;
inline constexpr unsigned mod_shift = 10, conv_shift = 7, avg_shift = 5;
inline constexpr std::uint16_t therm_mode = 1u << 4, polarity = 1u << 3, dr_alert = 1u << 2;
inline constexpr std::uint16_t soft_reset = 1u << 1;
// The bits a write sets and a read returns (MOD, CONV, AVG, T/nA, POL, DR/Alert).
inline constexpr std::uint16_t writable = 0x0FFC;
} // namespace cfg

inline constexpr std::uint16_t device_id_value = 0x117; // DID[11:0]
inline constexpr std::uint16_t reset_temperature = 0x8000;
// Conversion time per averaged conversion, worst case (SNOSD82D 6.5: 17.5 ms).
inline constexpr std::uint32_t conversion_max_us = 17'500;
inline constexpr std::uint32_t reset_us = 2'000;            // soft reset (Table 7-6)
inline constexpr std::uint32_t eeprom_busy_max_us = 10'000; // POR load ~1.5 ms; margin

enum class mode : std::uint8_t { continuous = 0, shutdown = 1 };
enum class averaging : std::uint8_t { none = 0, x8 = 1, x32 = 2, x64 = 3 };

constexpr std::uint32_t conversions(averaging a) noexcept {
  constexpr std::array<std::uint32_t, 4> n{1, 8, 32, 64};
  return n[static_cast<std::size_t>(a) & 3];
}

// What `sensor::configure` writes to the configuration register.
struct config {
  mode conversion_mode = mode::shutdown;
  std::uint8_t cycle = 4; // CONV[2:0], 0 to 7 (Table 7-7: 1 s by default)
  averaging average = averaging::x8;
  bool data_ready_on_alert = false; // DR/Alert: the ALERT pin follows Data_Ready
  friend constexpr bool operator==(const config&, const config&) = default;
  // Refuses a cycle over 7 and a mode or averaging outside its enumerators: each would
  // otherwise be masked into another field's bits or another setting.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return cycle <= 7 && static_cast<std::uint8_t>(conversion_mode) <= 1 &&
           static_cast<std::uint8_t>(average) <= 3;
  }
};

// The configuration register's writable bits for `c` with mode bits `mod`.
constexpr std::uint16_t config_word(const config& c, std::uint8_t mod) noexcept {
  return static_cast<std::uint16_t>((std::uint16_t{mod} & 3u) << cfg::mod_shift |
                                    (std::uint16_t{c.cycle} & 7u) << cfg::conv_shift |
                                    (static_cast<std::uint16_t>(c.average) & 3u) << cfg::avg_shift |
                                    (c.data_ready_on_alert ? cfg::dr_alert : 0u));
}

struct temperature {
  std::int16_t raw = 0; // 7.8125 m°C per LSB
  [[nodiscard]] constexpr double celsius() const noexcept { return raw * 0.0078125; }
  // Exactly, in units of 1/128 °C rounded toward zero to whole millidegrees.
  [[nodiscard]] constexpr std::int32_t millicelsius() const noexcept {
    return static_cast<std::int32_t>(raw) * 1000 / 128;
  }
  friend constexpr bool operator==(const temperature&, const temperature&) = default;
};

// The plausible range: the part works from -55 to +150 °C; a reading outside -60 to +160
// °C (or the reset value) is not a temperature this sensor reports.
inline constexpr std::int16_t plausible_min = -60 * 128;
inline constexpr std::int16_t plausible_max = 160 * 128;

// The temperature register's two bytes (MSB first) as a reading, or why not. Device input:
// fuzzed (tmp117 driver target).
constexpr serial_bus::result<temperature>
decode_temperature(std::span<const std::uint8_t, 2> b) noexcept {
  const auto u = static_cast<std::uint16_t>(std::uint16_t{b[0]} << 8 | b[1]);
  if (u == reset_temperature)
    return std::unexpected(serial_bus::device_error::not_ready);
  const auto v = static_cast<std::int16_t>(u);
  if (v < plausible_min || v > plausible_max)
    return std::unexpected(serial_bus::device_error::bad_value);
  return temperature{v};
}

struct timing {
  std::uint32_t poll_us = 1'000; // between two looks at a status bit; at least 1
};

template <serial_bus::i2c_endpoint I2c, serial_bus::delay Delay>
class sensor {
public:
  constexpr sensor(I2c& bus, Delay& delay, timing t = {}) noexcept
      : bus_(&bus), delay_(&delay), t_(t) {
    if (t_.poll_us == 0)
      t_.poll_us = 1;
  }

  // The identity, then the EEPROM load. Returns the die revision (Device_ID[15:12]).
  serial_bus::result<std::uint8_t> probe() noexcept {
    const auto id = read16(reg::device_id);
    if (!id)
      return std::unexpected(id.error());
    if ((*id & 0x0FFFu) != device_id_value)
      return std::unexpected(serial_bus::device_error::wrong_id);
    if (auto r = wait_eeprom(); !r)
      return std::unexpected(r.error());
    return static_cast<std::uint8_t>(*id >> 12);
  }

  serial_bus::result<void> configure(const config& c) noexcept {
    if (!c.valid())
      return std::unexpected(serial_bus::device_error::out_of_range);
    const std::uint16_t w = config_word(c, static_cast<std::uint8_t>(c.conversion_mode));
    if (auto r = write16(reg::configuration, w); !r)
      return r;
    const auto back = read16(reg::configuration);
    if (!back)
      return std::unexpected(back.error());
    if ((*back & cfg::writable) != w)
      return std::unexpected(serial_bus::device_error::verify_failed);
    cfg_ = c;
    return {};
  }

  // One conversion with the configured averaging (MOD = 11). The configuration is read
  // first: an earlier result that nobody looked at (the part converts by itself from
  // power-on) leaves Data_Ready set, only a read clears it, and `measure` would take that
  // result for the new one.
  serial_bus::result<void> start_one_shot() noexcept {
    if (const auto cleared = data_ready(); !cleared)
      return std::unexpected(cleared.error());
    return write16(reg::configuration, config_word(cfg_, 3));
  }

  // Data_Ready. Reading the configuration register clears it (and the alert flags).
  serial_bus::result<bool> data_ready() noexcept {
    const auto v = read16(reg::configuration);
    if (!v)
      return std::unexpected(v.error());
    return (*v & cfg::data_ready) != 0;
  }

  serial_bus::result<temperature> read() noexcept {
    std::array<std::uint8_t, 2> b{};
    if (auto r = read_reg(reg::temperature, b); !r)
      return std::unexpected(r.error());
    auto t = decode_temperature(b);
    if (!t && t.error() == serial_bus::device_error::bad_value)
      ++implausible_;
    return t;
  }

  // A one-shot conversion, waited for: at most the averaged conversion's worst case plus
  // two polls, then not_ready.
  serial_bus::result<temperature> measure() noexcept {
    if (auto r = start_one_shot(); !r)
      return std::unexpected(r.error());
    const std::uint32_t polls = conversion_max_us * conversions(cfg_.average) / t_.poll_us + 2;
    for (std::uint32_t i = 0; i < polls; ++i) {
      delay_->wait_us(t_.poll_us);
      const auto ready = data_ready();
      if (!ready)
        return std::unexpected(ready.error());
      if (*ready)
        return read();
    }
    ++timeouts_;
    return std::unexpected(serial_bus::device_error::not_ready);
  }

  // The configuration returns to the EEPROM's (factory: continuous, 1 s, 8 averages);
  // the driver's copy follows.
  serial_bus::result<void> soft_reset() noexcept {
    if (auto r = write16(reg::configuration,
                         static_cast<std::uint16_t>(
                             config_word(cfg_, static_cast<std::uint8_t>(cfg_.conversion_mode)) |
                             cfg::soft_reset));
        !r)
      return r;
    delay_->wait_us(reset_us);
    cfg_ = config{mode::continuous, 4, averaging::x8, false};
    return wait_eeprom();
  }

  [[nodiscard]] constexpr const config& configuration() const noexcept { return cfg_; }
  [[nodiscard]] constexpr std::uint64_t timeouts() const noexcept { return timeouts_; }
  [[nodiscard]] constexpr std::uint64_t implausible() const noexcept { return implausible_; }

private:
  serial_bus::result<void> read_reg(std::uint8_t r, std::span<std::uint8_t, 2> b) noexcept {
    const std::array<std::uint8_t, 1> p{r};
    if (auto x = bus_->write_read(p, b); !x)
      return std::unexpected(serial_bus::to_device_error(x.error()));
    return {};
  }
  serial_bus::result<std::uint16_t> read16(std::uint8_t r) noexcept {
    std::array<std::uint8_t, 2> b{};
    if (auto x = read_reg(r, b); !x)
      return std::unexpected(x.error());
    return static_cast<std::uint16_t>(std::uint16_t{b[0]} << 8 | b[1]);
  }
  serial_bus::result<void> write16(std::uint8_t r, std::uint16_t v) noexcept {
    const std::array<std::uint8_t, 3> w{r, static_cast<std::uint8_t>(v >> 8),
                                        static_cast<std::uint8_t>(v)};
    if (auto x = bus_->write(w); !x)
      return std::unexpected(serial_bus::to_device_error(x.error()));
    return {};
  }
  // EEPROM_Busy (unlock register bit 14), polled until clear: at most eeprom_busy_max_us.
  serial_bus::result<void> wait_eeprom() noexcept {
    const std::uint32_t polls = eeprom_busy_max_us / t_.poll_us + 2;
    for (std::uint32_t i = 0; i < polls; ++i) {
      const auto v = read16(reg::eeprom_unlock);
      if (!v)
        return std::unexpected(v.error());
      if ((*v & unlock_eeprom_busy) == 0)
        return {};
      delay_->wait_us(t_.poll_us);
    }
    ++timeouts_;
    return std::unexpected(serial_bus::device_error::not_ready);
  }

  I2c* bus_;
  Delay* delay_;
  timing t_;
  config cfg_{mode::continuous, 4, averaging::x8, false}; // the factory configuration
  std::uint64_t timeouts_ = 0, implausible_ = 0;
};

} // namespace vtr::ti::tmp117
