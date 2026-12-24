// Asks a flash chip who it is. spi_who.cpp runs it on a simulated bus, spi_pi.cpp on a
// Raspberry Pi's.
#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/spi/spi.hpp>

namespace who {
namespace spi = vtr::spi;

// guide: who
// The maker (0xef is Winbond), the kind, and the size: 20 is 2 to the 20th bytes, as most
// makers count.
using identity = std::array<std::uint8_t, 3>;

// `buffer` is empty, with room for 4 bytes. When nobody is there, all three are 0.
vtr::task<spi::result<identity>> who_is_there(spi::device auto& chip, vtr::lease buffer) {
  buffer.append(4)[0] = std::byte{0x9f}; // the command, then room for the answer
  const auto done = co_await chip.transfer(std::move(buffer), spi::message::write_read(1, 3));
  if (!done.status)
    co_return std::unexpected(done.status.error());
  identity found{};
  if (done.buffer.bytes()[1] != std::byte{0xff}) // else nobody drives the line: it rests high
    for (std::size_t i = 0; i < found.size(); ++i)
      found[i] = std::to_integer<std::uint8_t>(done.buffer.bytes()[1 + i]);
  co_return found;
}
// guide: end
} // namespace who
