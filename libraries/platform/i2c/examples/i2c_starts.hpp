// Counts how often a device was started, in an AT24C02: a memory of 256 bytes on I2C that
// needs no power to remember. i2c_starts.cpp runs it on a simulated bus, i2c_pi.cpp on a
// Raspberry Pi's.
#pragma once

#include <cstdint>
#include <vtr/core/bytes.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/io/timer.hpp>

namespace starts {
namespace i2c = vtr::i2c;

// guide: count
// Adds one to the number at 0x20 and returns it.
vtr::task<i2c::result<std::uint32_t>> count_start(vtr::io::timer_service auto& time,
                                                  i2c::chip auto& memory) {
  // While the memory stores what it was given it refuses its address, for 5 ms at most.
  const auto limit = vtr::time::milliseconds(10);
  const auto read = [&] { return i2c::read_register<4>(memory, 0x20); };

  const auto before = co_await i2c::when_ready(time, limit, read);
  if (!before)
    co_return std::unexpected(before.error());
  auto number = vtr::from_be<std::uint32_t>(*before);
  number = number == 0xffff'ffff ? 1 : number + 1; // a new chip is all ones

  const auto stored = co_await i2c::when_ready(
      time, limit, [&] { return i2c::write_register(memory, 0x20, vtr::to_be(number)); });
  if (!stored)
    co_return std::unexpected(stored.error());

  const auto after = co_await i2c::when_ready(time, limit, read); // did it keep it?
  if (!after)
    co_return std::unexpected(after.error());
  if (vtr::from_be<std::uint32_t>(*after) != number)
    co_return std::unexpected(i2c::error::fault);
  co_return number;
}
// guide: end
} // namespace starts
