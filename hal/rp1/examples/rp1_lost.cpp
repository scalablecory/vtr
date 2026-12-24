// What a program sees when a part is taken already, and when the Pi 5's I/O chip is lost.
#include "rp1_quiz.hpp"

#include "../tests/fixture.hpp" // the models: only this file needs them
#include "../tests/gpio_model.hpp"
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/rp1.hpp>

namespace rp1 = vtr::rp1;
namespace gpio = vtr::gpio;

int main() {
  rp1_tests::fixture bench;
  rp1_tests::gpio_model wires(bench.rp1);
  rp1::chip<rp1_tests::window> chip;
  auto blocks = bench.bring_up(chip) ? rp1::claim_gpio(chip) : std::unexpected(rp1::error::not_rp1);
  if (!blocks)
    return 1;
  rp1::gpio_bank<rp1_tests::window, true> pins(std::move(*blocks), rp1::bank_voltage::v3_3);
  auto button = pins.take_input(5, gpio::pull::up);
  auto lamp = pins.take_output(23, true);
  if (!button || !lamp)
    return 1;

  // guide: taken
  if (rp1::claim_gpio(chip).error() == rp1::error::in_use)
    std::puts("the pins have an owner already");
  if (pins.take_input(23).error() == gpio::error::in_use)
    std::puts("pin 23 is taken");
  // guide: end

  quiz::question now;
  vtr::start_detached(quiz::player("red", *button, *lamp, now));
  // guide: lost
  bench.rp1.link_down(); // from here on the processor does not reach the chip
  pins.poll();
  if (pins.gone() != 0) { // how many looks found no chip, ever
    std::printf("the chip is gone; %d task still waits for the button\n", now.playing);
    lamp->write(false); // goes nowhere, and says nothing
    std::printf("the lamp is %s\n", wires.wire(23) ? "still on" : "off");
    now.solved.request_cancel();
    pins.poll(); // here the wait ends, as canceled
    std::printf("canceled: %d tasks wait\n", now.playing);
  }
  if (pins.take_input(7).error() == gpio::error::fault)
    std::puts("no more pins can be taken");
  // guide: end
}
