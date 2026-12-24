// The application's half of the target programs of decision 0243: a thermometer and a memory
// on I2C, written once. i2c_target.cpp runs it on a simulated bus, i2c_target_pi.cpp on a
// Raspberry Pi 3, and hal/rp2350/examples/rp2350_target.cpp on a Pico 2. In no CMakeLists.txt:
// it does not compile until the calls exist.
#pragma once

#include <cstdint>
#include <cstdio>
#include <vtr/core/bytes.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/io/timer.hpp>

namespace target {
namespace i2c = vtr::i2c;

// guide: room
// Shows one room. The sensor, a TMP117, has its temperature in register 0, in steps of 1/128
// of a degree. One line for the wire, one for the number.
vtr::task<void> show_room(const char* room, i2c::chip auto& sensor) {
  const auto bytes = co_await i2c::read_register<2>(sensor, 0x00);
  if (!bytes) {
    std::printf("%s: %s\n", room, describe(bytes.error()));
    co_return;
  }
  const auto steps = vtr::from_be<std::int16_t>(*bytes);
  if (steps == -32768) // what the chip has until it has measured once
    std::printf("%s: not yet\n", room);
  else
    std::printf("%s: %.2f C\n", room, steps / 128.0);
}
// guide: end

// guide: count
// Adds one to the number at 0x20 of an AT24C02 and returns it. While the memory stores what it
// was given it refuses its address, for 5 ms at most: when_ready asks again, a millisecond
// apart, and gives up after 10.
vtr::task<i2c::result<std::uint32_t>> count_start(vtr::io::timer_service auto& time,
                                                  i2c::chip auto& memory) {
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
} // namespace target
