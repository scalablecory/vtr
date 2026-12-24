// The thermometer of a freezer. designware_freezer.cpp runs it on a model of the I2C block,
// designware_freezer_pico2.cpp has the lines for a board.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/i2c/i2c.hpp>

namespace freezer {
namespace i2c = vtr::i2c;

// Asks a TMP117 for its temperature: register 0, two bytes, in steps of 1/128 of a degree.
// `buffer` is empty, with room for 3 bytes.
vtr::task<i2c::result<double>> ask(i2c::device auto& sensor, vtr::lease buffer) {
  buffer.append(3)[0] = std::byte{0}; // the register, then room for what it holds
  const auto done = co_await sensor.transfer(std::move(buffer), i2c::message::write_read(1, 2));
  if (!done.status)
    co_return std::unexpected(done.status.error());
  const auto bytes = done.buffer.bytes();
  const auto steps = static_cast<std::int16_t>(std::to_integer<unsigned>(bytes[1]) << 8 |
                                               std::to_integer<unsigned>(bytes[2]));
  co_return steps / 128.0;
}

constexpr const char* reason(i2c::error error) {
  switch (error) {
  case i2c::error::nack_address:
    return "nobody answers: is the cable in?";
  case i2c::error::bus_stuck:
    return "something holds a wire down";
  default:
    return "the bus failed";
  }
}

} // namespace freezer
