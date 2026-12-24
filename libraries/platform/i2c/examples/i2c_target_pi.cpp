// Target program of decision 0243: the board's side of i2c_target.hpp on a Raspberry Pi 3
// without an operating system. The thermometer and the memory are both on pins 3 and 5 of its
// header (GPIO 2 and 3). In no CMakeLists.txt: it does not compile until the calls exist.
#include "i2c_target.hpp"

#include <vtr/bcm2835/bsc.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace pi = vtr::bcm2835;
namespace i2c = vtr::i2c;
using registers = vtr::regs::mmio_bus<>;

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided. In QEMU,
// `emulated` leaves out the look at the two lines, which reads low there.
i2c::result<std::uint32_t> start_on_pi(std::uint32_t core_hz, bool emulated) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::bsc1)) // GPIO 2 is SDA, GPIO 3 is SCL
    return std::unexpected(i2c::error::fault);

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them; grows
  // Both chips keep their place when a late loop makes a STOP of a repeated START, and QEMU
  // always does. The lines: with one held low, this bus would read zeros and not notice.
  pi::bsc bus(registers(0x3f80'4000), clock,
              {.core_hz = core_hz, .restart_may_become_stop_start = true, .lines = !emulated},
              pi::bsc_lines(pins, 2, 3));

  auto sensor = i2c::chip_at(bus, buffers, 0x48, 100'000);
  auto memory = i2c::chip_at(bus, buffers, 0x50, 100'000);
  if (!sensor || !memory)
    return std::unexpected(i2c::error::in_use);

  // From here on, as on the bench and as on any other board.
  vtr::exec::run(time, target::show_room("kitchen", *sensor), bus);
  return vtr::exec::run(time, target::count_start(time, *memory), bus);
}
