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
  // The reads of a call, each of one register. The settings are written before `check`.
  enum class step : std::uint8_t { look, identity, starting, check, value };
  static constexpr std::uint8_t register_of(step at) noexcept {
    switch (at) {
    case step::identity:
      return reg::device_id.number;
    case step::starting:
      return reg::eeprom_unlock.number;
    case step::value:
      return reg::temperature.number;
    default:
      return reg::configuration.number;
    }
  }
  // What a call wants, and what its first read found.
  struct call_state {
    std::uint16_t settings;
    bool set_up = false; // the sensor had the settings
  };
  // What is read after `done`, which gave `word`; or the call's answer, when that is an error.
  serial_bus::result<step> after(step done, std::uint16_t word, call_state& call) noexcept;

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
  call_state call{.settings = config_word(wanted, 0)}; // 0: continuous
  time::instant limit{};                               // for a sensor that is just starting

  // One read in a loop and not one for each step: a frame has room for every await in its code.
  for (step at = step::look;;) {
    const time::instant looked = time_->now();
    const auto got = co_await i2c::read_register<2>(chip_, register_of(at));
    if (!got)
      co_return std::unexpected(detail::error_of(got.error()));
    if (at == step::value) {
      owed_ = false;
      co_return decode_temperature(std::span<const std::byte, 2>(*got));
    }
    const auto next = after(at, detail::word_of(*got), call);
    if (!next)
      co_return std::unexpected(next.error());
    if (*next == step::starting && at != step::starting) {
      limit = time_->now() + time::microseconds(eeprom_busy_max_us);
    } else if (*next == step::starting) {
      if (looked >= limit)
        co_return std::unexpected(device_error::not_ready);
      co_await io::pause_until(*time_, std::min(time_->now() + time::milliseconds(1), limit), {});
    } else if (*next == step::check) {
      const std::array bytes{static_cast<std::byte>(call.settings >> 8),
                             static_cast<std::byte>(call.settings)};
      const auto written = co_await i2c::write_register(chip_, reg::configuration.number, bytes);
      if (!written)
        co_return std::unexpected(detail::error_of(written.error()));
    }
    at = *next;
  }
}

template <i2c::chip Chip, io::timer_service Timers>
serial_bus::result<typename thermometer<Chip, Timers>::step>
thermometer<Chip, Timers>::after(step done, std::uint16_t word, call_state& call) noexcept {
  using serial_bus::device_error;
  switch (done) {
  case step::look:
    call.set_up = (word & cfg::writable) == call.settings;
    owed_ = owed_ || (word & cfg::data_ready) != 0;
    if (call.set_up && known_)
      break;
    known_ = false;
    return step::identity;
  case step::identity:
    if ((word & 0x0FFFu) != device_id_value)
      return std::unexpected(device_error::wrong_id);
    return step::starting;
  case step::starting:
    // The factory's settings are loaded after the power comes, and a write is ignored meanwhile.
    if ((word & unlock_eeprom_busy) != 0)
      return step::starting;
    known_ = true;
    if (call.set_up)
      break;
    owed_ = false; // from before it lost its settings
    return step::check;
  case step::check:
    if ((word & cfg::writable) != call.settings)
      return std::unexpected(device_error::verify_failed);
    break;
  case step::value:
    break;
  }
  if (!owed_)
    return std::unexpected(device_error::empty);
  return step::value;
}

} // namespace vtr::ti::tmp117
