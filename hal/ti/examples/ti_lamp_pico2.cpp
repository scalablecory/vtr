// The board's side of ti_lamp.hpp: a Raspberry Pi Pico 2 with no operating system. The
// thermometer has SDA on GPIO 2 and SCL on GPIO 3, the button is between GPIO 4 and ground, the
// lamp on GPIO 17. A start-up of your own calls it. Compiled for the chip by the build; it has
// not run on one.
#include "ti_lamp.hpp"

#include <cstdint>
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/gpio_bank.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/timer_clock.hpp>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/ti/tmp117.hpp>

// guide: board
namespace rp = vtr::rp2350;
using registers = vtr::regs::mmio_bus<>;

constexpr std::uint32_t clock_hz = 150'000'000;

// Runs the lamp. Returns only when a part of the board did not start, and then its name.
const char* run_guard(const registers& resets, auto& gpio, auto& pins, auto& lamp,
                      void (*say)(const char*)) {
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb),
                                resets});
  if (!clocks.start(rp::plan_12mhz)) // from the board's 12 MHz crystal
    return "the clocks did not start";
  if (!rp::resets<registers>(resets).release(rp::reset_bit(rp::block_reset::timer0) |
                                             rp::reset_bit(rp::block_reset::i2c1)))
    return "the timer or the I2C block did not start";
  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);
  rp::timer_clock clock(timer, clock_hz);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};

  rp::i2c_master controller(registers(rp::base::i2c1), resets, rp::block_reset::i2c1,
                            rp::gpio_i2c_lines(gpio, 2, 3), clock, clock_hz, 400'000);
  if (!controller.open())
    return "the thermometer's bus did not start";
  vtr::paged_buffer_pool<> buffers(16); // before the bus
  vtr::i2c::immediate bus(controller);
  auto chip = vtr::i2c::chip_at(bus, buffers, 0x48, 400'000);
  auto button = pins.template take_input<4>(vtr::gpio::pull::up);
  if (!chip || !button)
    return "the button's pin cannot be used";
  vtr::ti::tmp117::thermometer sensor(*std::move(chip), time);

  vtr::exec::run(time, guard(time, sensor, *button, lamp, say), pins, bus);
  return "the lamp's program ended";
}

// Lights the lamp before all else. It stays on when something does not start.
[[noreturn]] void lamp_on_pico2(void (*say)(const char*)) {
  const registers resets(rp::base::resets);
  const bool there = rp::resets<registers>(resets).release(
      rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0));
  rp::gpio<registers> gpio(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::gpio_bank pins(gpio);
  auto lamp = pins.take_output<17>(true);
  say(there && lamp ? run_guard(resets, gpio, pins, *lamp, say) : "the lamp's pin did not start");
  vtr::cortex_m::halt(); // the lamp keeps its pin
}
// guide: end
