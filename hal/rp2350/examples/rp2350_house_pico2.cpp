// The board's side of rp2350_house.hpp: a Raspberry Pi Pico 2. The sensor has SDA on GPIO 2 and
// SCL on GPIO 3, the button is between GPIO 4 and ground, the lamp on GPIO 17. Compiled for the
// chip by the build; it has not run on one.
#include "rp2350_house.hpp"

#include <cstddef>
#include <cstdint>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/gpio_bank.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/timer_clock.hpp>
#include <vtr/time/time.hpp>

bool live_on_pico2(void (*show)(vtr::i2c::result<double>));

// guide: board
namespace rp = vtr::rp2350;
using registers = vtr::regs::mmio_bus<>;

constexpr std::uint32_t clock_hz = 150'000'000;

// Returns false when the board does not start, and otherwise not at all.
bool live_on_pico2(void (*show)(vtr::i2c::result<double>)) {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb), resets,
                                registers(rp::base::rosc)});
  if (!clocks.start(rp::plan_12mhz) || // from the board's 12 MHz crystal
      !rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::i2c1)))
    return false;

  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);
  rp::timer_clock clock(timer, clock_hz);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};

  rp::gpio<registers> gpio(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::gpio_bank pins(gpio); // pins that are taken once, and that a task can wait for
  auto button = pins.take_input<4>(vtr::gpio::pull::up);
  auto lamp = pins.take_output<17>(false);

  rp::i2c_master controller(registers(rp::base::i2c1), resets, rp::block_reset::i2c1,
                            rp::gpio_i2c_lines(gpio, 2, 3), clock, clock_hz, 400'000);
  if (!controller.open())
    return false;
  vtr::fixed_buffer_pool<16, 2> buffers; // of a fixed size; before the bus
  vtr::i2c::immediate bus(controller);   // a call is done when it returns
  auto sensor = vtr::i2c::chip_at(bus, buffers, 0x48, 400'000);
  if (!button || !lamp || !sensor)
    return false;

  vtr::exec::run(time, house::live(time, *sensor, *button, *lamp, show), pins, bus);
  return true;
}
// guide: end
