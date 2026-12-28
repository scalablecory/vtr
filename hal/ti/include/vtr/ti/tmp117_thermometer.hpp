// The TMP117 for a task: its newest temperature, awaited, from a chip on any i2c::controller.
//
//   tmp117::thermometer sensor(*std::move(chip), time);     // i2c::chip_at's chip, the timers
//   ...
//   const auto now = co_await sensor.latest({.cycle = 2});  // now and then
//   if (now)
//     show(now->celsius());
//   else
//     say(describe(now.error()));
//
// For a program that looks now and then and that nothing may stop. A sensor that is missing, was
// plugged in only now or lost its power is set up by the same call, so there is no start to write
// beside it. (tmp117.hpp has `sensor`, for a program without tasks, which starts conversions and
// waits for them.)
//
// It allocates the frame of each call. A bus that holds the core for a transaction, as
// i2c::immediate does, holds it here too: four to six transactions when the sensor is set up, two
// or three at any other look.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/i2c.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/ti/tmp117.hpp>
#include <vtr/time/time.hpp>

namespace vtr::ti::tmp117 {

namespace detail {
// A failed transaction as a device's driver says it. What the program's own set-up of the bus can
// cause (no buffer, a buffer that is too small) is `fault`.
constexpr serial_bus::device_error error_of(i2c::error why) noexcept {
  using serial_bus::device_error;
  switch (why) {
  case i2c::error::nack_address:
    return device_error::nak_address;
  case i2c::error::nack_data:
    return device_error::nak_data;
  case i2c::error::arbitration_lost:
  case i2c::error::bus_stuck:
    return device_error::arbitration;
  case i2c::error::timeout:
  case i2c::error::clock_stretch_timeout:
    return device_error::timeout;
  default:
    return device_error::fault;
  }
}
constexpr std::uint16_t word_of(const std::array<std::byte, 2>& read) noexcept {
  return static_cast<std::uint16_t>(std::to_integer<unsigned>(read[0]) << 8 |
                                    std::to_integer<unsigned>(read[1]));
}
} // namespace detail

// One TMP117. It owns the chip's binding; the timers outlive it, and it outlives its calls.
template <i2c::chip Chip, io::timer_service Timers>
class thermometer {
public:
  thermometer(Chip chip, Timers& time) noexcept : chip_(std::move(chip)), time_(&time) {}

  // What the sensor has measured since the last look. It converts by itself as `wanted` says,
  // whatever its mode. Look less often than its cycle, and with one call at a time.
  //
  // Each look reads the configuration first. When it is not `wanted`, the sensor is set up, and
  // the answer is `empty`: the first measurement comes later. `empty` too when no conversion has
  // ended since the last look. So a temperature is always a new one, and one that the bus failed
  // to bring is there at the next look. The identity is checked when the sensor is set up, and at
  // the first look. Only a sensor that is just starting is waited for, up to 10 ms.
  //
  // Returns also the bus's failure (nak_address: nobody is there); `wrong_id` for another part, to
  // which nothing is written; `not_ready` when the start does not end, and, once, for a sensor that
  // lost its power before it gave a late value, when `wanted` is the factory's setting;
  // `verify_failed` when the settings do not stay; `bad_value` for a temperature that the part
  // never gives; `out_of_range` for a `wanted` that is not valid(), before the bus. Throws only
  // when there is no memory for its frame.
  task<serial_bus::result<temperature>> latest(config wanted);

private:
  auto read(std::uint8_t reg) noexcept { return i2c::read_register<2>(chip_, reg); }

  Chip chip_;
  Timers* time_;
  bool known_ = false; // the part's identity was read and is a TMP117's
  bool owed_ = false;  // a look saw Data_Ready, which it cleared, and has no value yet
};

template <i2c::chip Chip, io::timer_service Timers>
task<serial_bus::result<temperature>> thermometer<Chip, Timers>::latest(config wanted) {
  using serial_bus::device_error;
  if (!wanted.valid())
    co_return std::unexpected(device_error::out_of_range);
  const std::uint16_t settings = config_word(wanted, 0); // 0: continuous

  const auto now = co_await read(reg::configuration.number);
  if (!now)
    co_return std::unexpected(detail::error_of(now.error()));
  const bool set_up = (detail::word_of(*now) & cfg::writable) == settings;
  owed_ = owed_ || (detail::word_of(*now) & cfg::data_ready) != 0;

  if (!set_up || !known_) {
    known_ = false;
    const auto id = co_await read(reg::device_id.number);
    if (!id)
      co_return std::unexpected(detail::error_of(id.error()));
    if ((detail::word_of(*id) & 0x0FFFu) != device_id_value)
      co_return std::unexpected(device_error::wrong_id);
    // The factory's settings are loaded after the power comes, and a write is ignored meanwhile.
    const time::instant limit = time_->now() + time::microseconds(eeprom_busy_max_us);
    for (;;) {
      const time::instant looked = time_->now();
      const auto unlock = co_await read(reg::eeprom_unlock.number);
      if (!unlock)
        co_return std::unexpected(detail::error_of(unlock.error()));
      if ((detail::word_of(*unlock) & unlock_eeprom_busy) == 0)
        break;
      if (looked >= limit)
        co_return std::unexpected(device_error::not_ready);
      co_await io::pause_until(*time_, std::min(time_->now() + time::milliseconds(1), limit), {});
    }
    known_ = true;
  }
  if (!set_up) {
    owed_ = false;
    const std::array bytes{static_cast<std::byte>(settings >> 8), static_cast<std::byte>(settings)};
    const auto written = co_await i2c::write_register(chip_, reg::configuration.number, bytes);
    if (!written)
      co_return std::unexpected(detail::error_of(written.error()));
    const auto back = co_await read(reg::configuration.number);
    if (!back)
      co_return std::unexpected(detail::error_of(back.error()));
    if ((detail::word_of(*back) & cfg::writable) != settings)
      co_return std::unexpected(device_error::verify_failed);
  }
  if (!owed_)
    co_return std::unexpected(device_error::empty);

  const auto value = co_await read(reg::temperature.number);
  if (!value)
    co_return std::unexpected(detail::error_of(value.error()));
  owed_ = false;
  co_return decode_temperature(std::span<const std::byte, 2>(*value));
}

} // namespace vtr::ti::tmp117
