// The thermometer of a freezer. designware_freezer.cpp runs it on a model of the I2C block,
// designware_freezer_pico2.cpp has the lines for a board.
#pragma once

#include <cstdint>
#include <expected>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/i2c/i2c.hpp>

namespace freezer {
namespace i2c = vtr::i2c;

using reading = std::expected<double, const char*>; // degrees, or why there are none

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

// Asks a TMP117 for its temperature: register 0, two bytes, in steps of 1/128 of a degree.
// `buffer` is empty, with room for 3 bytes.
vtr::task<reading> ask(i2c::device auto& sensor, vtr::lease buffer) {
  buffer.append(3)[0] = std::byte{0}; // the register, then room for what it holds
  const auto done = co_await sensor.transfer(std::move(buffer), i2c::message::write_read(1, 2));
  if (!done.status)
    co_return std::unexpected(reason(done.status.error()));
  const auto bytes = done.buffer.bytes();
  const auto steps = static_cast<std::int16_t>(std::to_integer<unsigned>(bytes[1]) << 8 |
                                               std::to_integer<unsigned>(bytes[2]));
  if (steps == -32768) // what the register holds until the sensor has measured once
    co_return std::unexpected("it has not measured yet");
  co_return steps / 128.0;
}

} // namespace freezer
