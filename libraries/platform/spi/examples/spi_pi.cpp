// The board's side of spi_who.hpp: a Raspberry Pi 3 without an operating system, with the
// chip on pins 19, 21, 23 and 24 of its header (GPIO 10, 9, 11 and 8). A start-up of your
// own calls it, with the memory from 0x3f00'0000 on mapped as device memory.
#include "spi_who.hpp"

#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/spi0.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

// guide: board
namespace pi = vtr::bcm2835;
namespace spi = vtr::spi;
using registers = vtr::regs::mmio_bus<>;

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided.
spi::result<who::identity> who_is_on_pi(std::uint32_t core_hz) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::spi0))
    return std::unexpected(spi::error::fault);

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them
  pi::spi0 bus(registers(0x3f20'4000), clock, {.core_hz = core_hz});
  auto chip = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 10'000'000});
  if (!chip)
    return std::unexpected(chip.error());
  return vtr::exec::run(who::who_is_there(*chip), bus);
}
// guide: end
