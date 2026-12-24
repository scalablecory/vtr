// The board's side of i2c_starts.hpp: a Raspberry Pi 3 without an operating system, with the
// memory on pins 3 and 5 of its header (GPIO 2 and 3). A start-up of your own calls it, with
// the memory from 0x3f00'0000 on mapped as device memory.
#include "i2c_starts.hpp"

#include <optional>
#include <vtr/bcm2835/bsc.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/coro/detached.hpp>

// guide: board
namespace pi = vtr::bcm2835;
namespace i2c = vtr::i2c;
using registers = vtr::regs::mmio_bus<>;

vtr::task<void> keep(vtr::task<i2c::result<std::uint32_t>> work,
                     std::optional<i2c::result<std::uint32_t>>& out_number) {
  out_number = co_await std::move(work);
}

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided.
i2c::result<std::uint32_t> count_start_on_pi(std::uint32_t core_hz, vtr::lease buffer) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::bsc1)) // GPIO 2 is SDA, GPIO 3 is SCL
    return std::unexpected(i2c::error::fault);

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  // The last field: this memory allows it, not every chip does, and QEMU needs it.
  pi::bsc bus(registers(0x3f80'4000), clock,
              {.core_hz = core_hz, .restart_may_become_stop_start = true});
  auto memory = bus.attach({.address = i2c::address::seven(0x50), .max_hz = 100'000});
  if (!memory)
    return std::unexpected(memory.error());

  std::optional<i2c::result<std::uint32_t>> number; // empty until the task has ended
  if (!vtr::start_detached(keep(starts::count_start(*memory, std::move(buffer)), number)))
    return std::unexpected(i2c::error::fault); // no memory for the task
  while (!number.has_value())
    bus.poll(); // often: twice in the time that a byte takes
  return *number;
}
// guide: end
