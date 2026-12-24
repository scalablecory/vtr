// The board's side of chip_facts.hpp: a Raspberry Pi 3 without an operating system, with the
// chip on pins 19, 21, 23 and 24 of its header (GPIO 10, 9, 11 and 8). A start-up of your own
// calls it, with the memory from 0x3f00'0000 on mapped as device memory.
#include "chip_facts.hpp"

#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/spi0.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

// guide: board
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// The loop asks again and again in place of sleeping.
struct never_idle {
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided.
bool show_chip_on_pi(std::uint32_t core_hz, int (*print)(const char*, ...)) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::spi0))
    return false;
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::spi0 bus(registers(0x3f20'4000), clock, {.core_hz = core_hz});
  auto line = bus.attach({.chip_select = 0, .max_hz = 25'000'000});
  if (!line)
    return false;

  vtr::paged_buffer_pool<> buffers{vtr::spi_nor::whole_page_buffer};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::spi_nor::device chip(loop, *line, buffers);
  never_idle idle;
  vtr::exec::run(loop, chip_facts::show(chip, print), idle, bus);
  return true;
}
// guide: end
