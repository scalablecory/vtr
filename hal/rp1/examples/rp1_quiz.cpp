// The quiz of rp1_quiz.hpp on a model of the Pi 5's I/O chip, which sits behind a model of
// PCI Express as it does on the board.
#include "rp1_quiz.hpp"

#include "../tests/fixture.hpp" // the models: only this file needs them
#include "../tests/gpio_model.hpp"
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/rp1.hpp>

namespace rp1 = vtr::rp1;
using vtr::gpio::pull;

int main() {
  rp1_tests::fixture bench; // the chip on its bus, and wires on its pins
  rp1_tests::gpio_model wires(bench.rp1);

  const auto found = rp1::identify(bench.dev);
  rp1::chip<rp1_tests::window> chip;
  if (!found || !chip.start(bench.dev, *found, bench.rp1.windows()))
    return 1;
  auto blocks = rp1::claim_gpio(chip); // the pins of the 40-pin header
  if (!blocks)
    return 1;
  rp1::gpio_bank<rp1_tests::window, true> pins(std::move(*blocks), rp1::bank_voltage::v3_3);

  auto red_button = pins.take_input(5, pull::up), blue_button = pins.take_input(6, pull::up);
  auto red_lamp = pins.take_output(23, false), blue_lamp = pins.take_output(24, false);
  if (!red_button || !blue_button || !red_lamp || !blue_lamp)
    return 1;
  quiz::question now;
  vtr::start_detached(quiz::player("red", *red_button, *red_lamp, now));
  vtr::start_detached(quiz::player("blue", *blue_button, *blue_lamp, now));

  wires.drive(6, false); // blue presses
  while (now.playing != 0)
    pins.poll();
  std::printf("%s was first; the red lamp is %s, the blue one %s\n", now.winner,
              wires.wire(23) ? "on" : "off", wires.wire(24) ? "on" : "off");
}
