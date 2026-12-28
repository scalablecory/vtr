// The fan of pwm_cooler.hpp on a Raspberry Pi Pico 2: what it uses of the board, and its program.
// pwm_pico2.cpp has it for the board, and tests/pwm_pico2_test.cpp runs it on a simulated one. It
// has not run on a board.
#pragma once

#include "pwm_cooler.hpp"

#include <vtr/io/cancel.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/ti/tmp117_thermometer.hpp>

namespace cooler {

// guide: pico2
namespace pico = vtr::pico2;

// GPIO 16 drives a transistor that pulls the fan's control wire low, so the fan turns at full
// speed when nobody decides. The thermometer has SDA on GPIO 2 and SCL on GPIO 3. What the
// program says can be read on GPIO 0, at 115,200 baud.
constexpr pico::parts wires(pico::pwm<16, pico::inverted>, pico::i2c<2, 3>, pico::text<0>,
                            pico::watchdog);

void run(auto& computer, vtr::io::cancel_token stop = {}) {
  auto [fan, bus, text, dog] = computer.start(); // in the order of the list
  vtr::ti::tmp117::thermometer thermometer(bus.chip(0x48), computer.time());
  computer.run(cool(computer.time(), thermometer, fan, dog, pico::say, stop));
}
// guide: end

} // namespace cooler
