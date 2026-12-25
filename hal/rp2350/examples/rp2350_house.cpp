// The house of rp2350_house.hpp on a PC: the chip's drivers on models of its timer, its pins and
// its I2C block, with a thermometer on the wire and a finger on the button.
#include "rp2350_house.hpp"

#include <cstdint>
#include <cstdio>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rp2350/gpio_bank.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/timer_clock.hpp>
#include <vtr/time/time.hpp>

#include <vtr/rp2350/testing/gpio_bus.hpp> // the models: only this file needs them
#include <vtr/rp2350/testing/i2c_model.hpp>
#include <vtr/rp2350/testing/models.hpp>

namespace rp = vtr::rp2350;
using hand = rp::testing::gpio_model::ext; // what is done to a pin from outside

constexpr std::uint32_t clock_hz = 150'000'000;

void show(vtr::i2c::result<double> celsius) {
  if (celsius)
    std::printf("         %.2f C\n", *celsius);
  else
    std::printf("         %s\n", describe(celsius.error()));
}

// What happens around the chip. The loop polls it, and 10 us go by each time.
struct surroundings {
  rp::testing::timer_model& timer;
  rp::testing::gpio_model& pins;
  rp::testing::i2c_model& wire;
  vtr::io::cancel_source& stop;
  bool lit = false;

  bool poll() {
    timer.advance(clock_hz / 100'000);
    const auto ms = static_cast<int>(timer.count / (clock_hz / 1000));
    const bool down = (ms >= 100 && ms < 400) || (ms >= 1200 && ms < 1250);
    pins.drive(4, down ? hand::low : hand::none);
    if (pins.level[17] != lit) {
      lit = !lit;
      std::printf("%4d ms: the lamp is %s\n", ms, lit ? "on" : "off");
    }
    if (ms == 1500)
      wire.devices.clear(); // the thermometer is unplugged
    if (ms == 2500)
      stop.request_cancel();
    return false; // it resumed no task itself
  }
};

int main() {
  rp::testing::timer_model timer;
  rp::testing::gpio_model pads;
  rp::testing::i2c_device thermometer{.addr = 0x48, .reg_bytes = 2};
  thermometer.mem[0] = 0x0a; // 21.5 times 128, the high byte first
  thermometer.mem[1] = 0xc0;
  rp::testing::i2c_model wire({thermometer});

  rp::timer_clock clock(rp::timer(timer.s.bus()), clock_hz);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  rp::gpio gpio(rp::testing::make_gpio(pads));
  rp::gpio_bank pins(gpio);
  auto button = pins.take_input<4>(vtr::gpio::pull::up);
  auto lamp = pins.take_output<17>(false);
  rp::i2c_master controller(wire.s.bus(), wire.resets.bus(), rp::block_reset::i2c1,
                            rp::testing::model_lines{&wire}, clock, clock_hz, 400'000);
  if (!controller.open())
    return 1;
  vtr::fixed_buffer_pool<16, 2> buffers;
  vtr::i2c::immediate bus(controller);
  auto sensor = vtr::i2c::chip_at(bus, buffers, 0x48, 400'000);
  if (!button || !lamp || !sensor)
    return 1;

  vtr::io::cancel_source stop;
  surroundings around{timer, pads, wire, stop};
  vtr::exec::run(time, house::live(time, *sensor, *button, *lamp, show, stop.token()), around, pins,
                 bus);
}
