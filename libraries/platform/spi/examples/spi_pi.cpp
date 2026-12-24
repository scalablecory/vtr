// The board's side of spi_who.hpp: a Raspberry Pi 3 without an operating system, with the
// chip on pins 19, 21, 23 and 24 of its header (GPIO 10, 9, 11 and 8). A start-up of your
// own calls it, with the memory from 0x3f00'0000 on mapped as device memory.
#include "spi_who.hpp"

#include <optional>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/spi0.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/coro/detached.hpp>

// guide: board
namespace pi = vtr::bcm2835;
namespace spi = vtr::spi;
using registers = vtr::regs::mmio_bus<>;

vtr::task<void> keep(vtr::task<spi::result<who::identity>> work,
                     std::optional<spi::result<who::identity>>& out_found) {
  out_found = co_await std::move(work);
}

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided.
spi::result<who::identity> who_is_on_pi(std::uint32_t core_hz, vtr::lease buffer) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::spi0))
    return std::unexpected(spi::error::fault);

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::spi0 bus(registers(0x3f20'4000), clock, {.core_hz = core_hz});
  auto chip = bus.attach({.chip_select = 0, .max_hz = 10'000'000});
  if (!chip)
    return std::unexpected(chip.error());

  std::optional<spi::result<who::identity>> found; // empty until the task has ended
  if (!vtr::start_detached(keep(who::who_is_there(*chip, std::move(buffer)), found)))
    return std::unexpected(spi::error::fault); // no memory for the task
  while (!found.has_value())
    bus.poll();
  return *found;
}
// guide: end
