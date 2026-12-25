// Asks a flash chip who it is. spi_who.cpp runs it on a simulated bus, spi_pi.cpp on a
// Raspberry Pi's.
#pragma once

#include <cstddef>
#include <vtr/coro/task.hpp>
#include <vtr/spi/chip.hpp>

namespace who {
namespace spi = vtr::spi;

// `identity` is mirrored in platforms/aarch64-kernel/demo/guides_pi_demo.cpp: change both.
// guide: who
struct identity {
  unsigned maker = 0; // 0xef is Winbond, 0 is nobody
  unsigned kind = 0;
  unsigned size = 0; // 20 is 2 to the 20th bytes, as most makers count
};

vtr::task<spi::result<identity>> who_is_there(spi::chip auto& flash) {
  const auto id = co_await spi::command<3>(flash, 0x9f);
  if (!id)
    co_return std::unexpected(id.error());
  if (spi::silent(*id)) // all ones or all zeros: no chip drives the line
    co_return identity{};
  const auto [maker, kind, size] = *id;
  co_return identity{std::to_integer<unsigned>(maker), std::to_integer<unsigned>(kind),
                     std::to_integer<unsigned>(size)};
}
// guide: end
} // namespace who
