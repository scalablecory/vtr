// Counts how often a device was started, in an AT24C02: a memory of 256 bytes on I2C that
// needs no power to remember. i2c_starts.cpp runs it on a simulated bus, i2c_pi.cpp on a
// Raspberry Pi's.
#pragma once

#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/i2c/i2c.hpp>

namespace starts {
namespace i2c = vtr::i2c;

// guide: ready
// One transaction, tried again while the chip refuses its address. It does so while it
// stores what it was given, for 5 ms at most. A try takes eleven clocks or more, so these
// go on for 11 ms.
vtr::task<i2c::completion> when_ready(i2c::device auto& memory, vtr::lease buffer,
                                      i2c::message message) {
  for (std::uint32_t tries = memory.clock_hz() / 1000;; --tries) {
    auto done = co_await memory.transfer(std::move(buffer), message);
    if (done.status || done.status.error() != i2c::error::nack_address || tries == 0)
      co_return done;
    buffer = std::move(done.buffer);
  }
}
// guide: end

// guide: count
// Adds one to the number at 0x20 and returns it. `buffer` is empty, with room for 5 bytes.
vtr::task<i2c::result<std::uint32_t>> count_start(i2c::device auto& memory, vtr::lease buffer) {
  const auto number_in = [](const vtr::lease& held) {
    std::uint32_t number = 0;
    for (const std::byte b : held.bytes().subspan(1))
      number = number << 8 | std::to_integer<std::uint32_t>(b);
    return number;
  };
  const auto read = i2c::message::write_read(1, 4); // send the address, then read the number
  buffer.append(5)[0] = std::byte{0x20};

  auto done = co_await when_ready(memory, std::move(buffer), read);
  if (!done.status)
    co_return std::unexpected(done.status.error());
  std::uint32_t number = number_in(done.buffer);
  number = number == 0xffff'ffff ? 1 : number + 1; // a new chip is all ones

  const auto bytes = done.buffer.bytes();
  for (std::size_t i = 0; i < 4; ++i)
    bytes[1 + i] = static_cast<std::byte>(number >> (24 - 8 * i));
  done = co_await when_ready(memory, std::move(done.buffer), i2c::message::write(5));
  if (!done.status)
    co_return std::unexpected(done.status.error());

  done = co_await when_ready(memory, std::move(done.buffer), read); // did it keep it?
  if (!done.status)
    co_return std::unexpected(done.status.error());
  if (number_in(done.buffer) != number)
    co_return std::unexpected(i2c::error::fault);
  co_return number;
}
// guide: end
} // namespace starts
