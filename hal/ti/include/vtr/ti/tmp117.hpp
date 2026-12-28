// The TI TMP117 digital temperature sensor on I2C (datasheet SNOSD82D): 16-bit registers
// behind an 8-bit pointer, MSB first; the result in two's complement, 7.8125 m°C per LSB.
//
//   probe            Device_ID (0x0F) must read 0x117 in its low 12 bits (wrong_id
//                    otherwise); then waits, bounded, for EEPROM_Busy to clear (the POR
//                    load takes about 1.5 ms, and writes made during it are ignored)
//   configure        mode (continuous or shutdown), conversion cycle, averaging; written
//                    and read back (verify_failed if the writable bits differ); a config
//                    that is not valid() is out_of_range, before the bus
//   start_one_shot   ends what the sensor is doing and clears Data_Ready, then one conversion,
//                    after which the sensor shuts down
//   data_ready       Data_Ready (configuration bit 13; reading the register clears it)
//   read             the temperature register; refuses the reset value 0x8000 (-256 °C:
//                    no conversion has finished) and anything outside -60 to +160 °C
//   measure          start_one_shot, wait for Data_Ready (bounded), read
//   latest           a new reading, or why there is none; sets the sensor up when it has to
//   soft_reset       configuration bit 1; waits 2 ms and for the EEPROM load (bounded)
//
// Every wait looks at once, then every `timing::poll_us`, and for the last time when the
// datasheet's worst case is over. A look too early only says no: a register may be read during
// a conversion and during the power-on load (7.5.1.1), and Data_Ready, cleared by the read
// before the start, comes with the conversion's end (7.6.3). The registers this driver never
// writes: the limits, the EEPROM and its unlock register (so it never programs the
// EEPROM), and the offset.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/serial_bus/driver.hpp>

namespace vtr::ti::tmp117 {

namespace reg {
using word = serial_bus::register_of<std::uint16_t>; // each is 16 bits, MSB first
inline constexpr word temperature{0x00}, configuration{0x01}, high_limit{0x02}, low_limit{0x03},
    eeprom_unlock{0x04}, offset{0x07}, device_id{0x0F};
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

// The same for a program that reads register 0 with i2c::read_register<2>.
constexpr serial_bus::result<temperature>
decode_temperature(std::span<const std::byte, 2> read) noexcept {
  return decode_temperature(
      serial_bus::bytes(std::to_integer<int>(read[0]), std::to_integer<int>(read[1])));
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
    known_ = false;
    const auto id = serial_bus::read_register(*bus_, reg::device_id);
    if (!id)
      return std::unexpected(id.error());
    if ((*id & 0x0FFFu) != device_id_value)
      return std::unexpected(serial_bus::device_error::wrong_id);
    if (auto r = wait_eeprom(); !r)
      return std::unexpected(r.error());
    known_ = true;
    return static_cast<std::uint8_t>(*id >> 12);
  }

  serial_bus::result<void> configure(const config& c) noexcept {
    if (!c.valid())
      return std::unexpected(serial_bus::device_error::out_of_range);
    owed_ = false;
    const std::uint16_t w = config_word(c, static_cast<std::uint8_t>(c.conversion_mode));
    if (auto r = serial_bus::write_register(*bus_, reg::configuration, w); !r)
      return r;
    const auto back = serial_bus::read_register(*bus_, reg::configuration);
    if (!back)
      return std::unexpected(back.error());
    if ((*back & cfg::writable) != w)
      return std::unexpected(serial_bus::device_error::verify_failed);
    cfg_ = c;
    return {};
  }

  // One conversion with the configured averaging (MOD = 11). The configuration is read
  // first: an earlier result that nobody looked at leaves Data_Ready set, only a read clears
  // it, and `measure` would take that result for the new one. A sensor that is converting, as
  // it does by itself from power-on, could end one just after that read. So it is shut down
  // first, which ends the conversion under way (7.4.2), at the cost of two more transfers.
  serial_bus::result<void> start_one_shot() noexcept {
    const auto now = serial_bus::read_register(*bus_, reg::configuration);
    if (!now)
      return std::unexpected(now.error());
    if ((*now >> cfg::mod_shift & 3u) != 1) {
      if (auto r = serial_bus::write_register(*bus_, reg::configuration, config_word(cfg_, 1)); !r)
        return r;
      if (const auto cleared = data_ready(); !cleared)
        return std::unexpected(cleared.error());
    }
    owed_ = false;
    return serial_bus::write_register(*bus_, reg::configuration, config_word(cfg_, 3));
  }

  // Data_Ready. Reading the configuration register clears it (and the alert flags).
  serial_bus::result<bool> data_ready() noexcept {
    const auto v = serial_bus::read_register(*bus_, reg::configuration);
    if (!v)
      return std::unexpected(v.error());
    return (*v & cfg::data_ready) != 0;
  }

  serial_bus::result<temperature> read() noexcept {
    const auto word = serial_bus::read_register(*bus_, reg::temperature);
    if (!word)
      return std::unexpected(word.error());
    owed_ = false;
    auto t = decode_temperature(serial_bus::bytes(*word >> 8, *word));
    if (!t && t.error() == serial_bus::device_error::bad_value)
      ++implausible_;
    return t;
  }

  // A one-shot conversion, waited for: at most the averaged conversion's worst case, then
  // not_ready.
  serial_bus::result<temperature> measure() noexcept {
    if (auto r = start_one_shot(); !r)
      return std::unexpected(r.error());
    if (auto r = wait(conversion_max_us * conversions(cfg_.average),
                      [this]() noexcept { return data_ready(); });
        !r)
      return std::unexpected(r.error());
    return read();
  }

  // What the sensor has measured since the last look, for a program that looks now and then
  // and that nothing may stop: a sensor that is missing, was plugged in only now or lost its
  // power is set up here, so there is no start to write beside it. The sensor converts by
  // itself as `wanted` says, whatever its mode. Look less often than its cycle.
  //
  // Each look reads the configuration first. When it is not `wanted`, this is probe() and
  // configure(), whose errors it returns, and then `empty`: the first measurement comes later.
  // `empty` too when no conversion has ended since the last look. So a temperature is always a
  // new one, and one that the bus failed to bring is there at the next look. The identity is
  // checked when the sensor is set up, and at the first look if no probe() came before. Only a
  // sensor that is just starting is waited for, for as long as probe() does. `not_ready`, once,
  // for one that lost its power before it gave such a late value, when `wanted` is the
  // factory's setting.
  serial_bus::result<temperature> latest(config wanted) noexcept {
    wanted.conversion_mode = mode::continuous;
    if (!wanted.valid())
      return std::unexpected(serial_bus::device_error::out_of_range);
    const auto now = serial_bus::read_register(*bus_, reg::configuration);
    if (!now)
      return std::unexpected(now.error());
    const bool set_up = (*now & cfg::writable) == config_word(wanted, 0);
    owed_ = owed_ || (*now & cfg::data_ready) != 0; // configure() takes it back
    if (!set_up || !known_) {
      if (auto r = probe(); !r)
        return std::unexpected(r.error());
    }
    if (!set_up) {
      if (auto r = configure(wanted); !r)
        return std::unexpected(r.error());
    }
    if (!owed_)
      return std::unexpected(serial_bus::device_error::empty);
    return read();
  }

  // The configuration returns to the EEPROM's (factory: continuous, 1 s, 8 averages);
  // the driver's copy follows.
  serial_bus::result<void> soft_reset() noexcept {
    const auto now = config_word(cfg_, static_cast<std::uint8_t>(cfg_.conversion_mode));
    if (auto r = serial_bus::write_register(*bus_, reg::configuration, now | cfg::soft_reset); !r)
      return r;
    delay_->wait_us(reset_us);
    owed_ = false;
    cfg_ = config{mode::continuous, 4, averaging::x8, false};
    return wait_eeprom();
  }

  [[nodiscard]] constexpr const config& configuration() const noexcept { return cfg_; }
  [[nodiscard]] constexpr std::uint64_t timeouts() const noexcept { return timeouts_; }
  [[nodiscard]] constexpr std::uint64_t implausible() const noexcept { return implausible_; }

private:
  // Until `ask()` says yes; not_ready, and counted, after limit_us.
  template <class Ask>
  serial_bus::result<void> wait(std::uint32_t limit_us, Ask ask) noexcept {
    const auto done = serial_bus::wait_until_us(*delay_, limit_us, t_.poll_us, ask);
    timeouts_ += !done && done.error() == serial_bus::device_error::not_ready;
    return done;
  }
  // EEPROM_Busy (unlock register bit 14) until it is clear.
  serial_bus::result<void> wait_eeprom() noexcept {
    return wait(eeprom_busy_max_us, [this]() noexcept -> serial_bus::result<bool> {
      const auto v = serial_bus::read_register(*bus_, reg::eeprom_unlock);
      if (!v)
        return std::unexpected(v.error());
      return (*v & unlock_eeprom_busy) == 0;
    });
  }

  I2c* bus_;
  Delay* delay_;
  timing t_;
  config cfg_{mode::continuous, 4, averaging::x8, false}; // the factory configuration
  bool known_ = false;                                    // probe() has found this part here
  bool owed_ = false; // latest() saw Data_Ready, which its look cleared, and has no value yet
  std::uint64_t timeouts_ = 0, implausible_ = 0;
};

} // namespace vtr::ti::tmp117
