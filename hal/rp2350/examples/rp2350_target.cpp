// Target program of decision 0243: a Raspberry Pi Pico 2 with a thermometer, a button and a
// lamp. The two tasks are those of i2c_target.hpp and gpio_target.hpp, unchanged: they run on a
// Raspberry Pi 3 and on the bench too. In no CMakeLists.txt: it does not compile until the
// calls exist.
#include "gpio_target.hpp" // libraries/platform/gpio/examples
#include "i2c_target.hpp"  // libraries/platform/i2c/examples

#include <cstdint>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/gpio_bank.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/timer.hpp>

namespace rp = vtr::rp2350;
using registers = vtr::regs::mmio_bus<>;

constexpr std::uint32_t clock_hz = 150'000'000;

// The timer, as the delay of the I2C block's driver.
struct timer_delay {
  rp::timer<registers>* timer;
  void wait_us(std::uint32_t us) noexcept {
    const auto end = timer->count() + std::uint64_t{us} * (clock_hz / 1'000'000);
    while (timer->count() < end) {
    }
  }
};

// The memory of the tasks, for the whole program: each task, and `pressed()` inside one, takes
// its frame from here and gives it back. When it is used up, the call that needs a frame throws
// out_of_space. The start-up hands it to vtr::alloc::install_system_pages before anything else.
// TO MEASURE at the build: what these two tasks need, and the smallest size that holds it.
alignas(16 * 1024) std::byte frames[32 * 1024];

vtr::task<void> house(vtr::exec::executor& time, auto& sensor, auto& button, auto& lamp) {
  co_await vtr::when_all(target::show_room("kitchen", sensor),
                         target::lamp_switch(time, button, lamp));
}

// The sensor has SDA on GPIO 2 and SCL on GPIO 3, the button is between GPIO 4 and ground, the
// lamp on GPIO 17. Returns false when the board does not start, and otherwise not at all.
bool house_on_pico2() {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb),
                                resets});
  if (!clocks.start(rp::plan_12mhz) || // from the board's 12 MHz crystal
      !rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::i2c1)))
    return false;

  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);
  timer_delay delay{&timer};
  rp::timer_clock clock(timer, clock_hz);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};

  rp::gpio<registers> gpio(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::gpio_bank pins(gpio); // pins that can be taken once, and waited for
  auto button = pins.take_input<4>(vtr::gpio::pull::up);
  auto lamp = pins.take_output<17>(false);

  rp::i2c_master controller(registers(rp::base::i2c1), resets, rp::block_reset::i2c1,
                            rp::gpio_i2c_lines(gpio, 2, 3), delay, clock_hz, 400'000);
  if (!controller.open())
    return false;
  vtr::fixed_buffer_pool<16, 2> buffers; // of a fixed size, for a chip with little memory
  vtr::i2c::immediate bus(controller);   // done when it returns: 0.12 ms for this sensor
  auto sensor = vtr::i2c::chip_at(bus, buffers, 0x48, 400'000);
  if (!button || !lamp || !sensor)
    return false;

  vtr::exec::run(time, house(time, *sensor, *button, *lamp), pins, bus);
  return true;
}
