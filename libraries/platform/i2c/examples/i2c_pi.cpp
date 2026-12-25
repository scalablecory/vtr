// The board's side of i2c_starts.hpp: a Raspberry Pi 3 without an operating system, with the
// memory on pins 3 and 5 of its header (GPIO 2 and 3). A start-up of your own calls it, with
// the memory from 0x3f00'0000 on mapped as device memory.
#include "i2c_starts.hpp"

#include <vtr/bcm2835/bsc.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

// guide: board
namespace pi = vtr::bcm2835;
namespace i2c = vtr::i2c;
using registers = vtr::regs::mmio_bus<>;

i2c::result<std::uint32_t> count_on(auto& bus, vtr::exec::executor& time, auto& buffers) {
  auto memory = i2c::chip_at(bus, buffers, 0x50, 100'000);
  if (!memory)
    return std::unexpected(memory.error());
  return vtr::exec::run(time, starts::count_start(time, *memory), bus);
}

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided.
i2c::result<std::uint32_t> count_start_on_pi(std::uint32_t core_hz, bool on_qemu) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::bsc1)) // GPIO 2 is SDA, GPIO 3 is SCL
    return std::unexpected(i2c::error::fault);

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them
  // The last field: this memory allows it, not every chip does, and QEMU needs it.
  const pi::bsc_config config{.core_hz = core_hz, .restart_may_become_stop_start = true};
  if (on_qemu) {
    pi::bsc bus(registers(0x3f80'4000), clock, config);
    return count_on(bus, time, buffers);
  }
  // A real bus looks at its two wires as well, so that a short is an error. QEMU has none.
  const pi::bus_lines wires(registers(0x3f20'0000), 2, 3);
  pi::bsc bus(registers(0x3f80'4000), clock, config, wires);
  return count_on(bus, time, buffers);
}
// guide: end
