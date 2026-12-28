// The lamp of ti_lamp.hpp on a Raspberry Pi Pico 2: what it uses of the board, and its program.
// ti_lamp_pico2.cpp has it for the board, and tests/ti_lamp_pico2_test.cpp runs it on a simulated
// one. It has not run on a board.
#pragma once

#include "ti_lamp.hpp"

#include <vtr/io/cancel.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/ti/tmp117_thermometer.hpp>

namespace heat_lamp {

// guide: board
namespace pico = vtr::pico2;

// The lamp on GPIO 17 is lit when nobody decides: before the program does, when it cannot start,
// and after its end, whatever that was. The button is between GPIO 4 and ground, the thermometer
// has SDA on GPIO 2 and SCL on GPIO 3. What the program says can be read on GPIO 0, at 115,200
// baud. The watchdog starts the board anew when the program hangs.
constexpr pico::parts wires(pico::output<17, pico::high>, pico::input<4>, pico::i2c<2, 3>,
                            pico::text<0>, pico::watchdog);

void run(auto& computer, vtr::io::cancel_token stop = {}) {
  auto [lamp, button, bus, text, dog] = computer.start(); // in the order of the list
  vtr::ti::tmp117::thermometer sensor(bus.chip(0x48), computer.time());
  computer.run(guard(computer.time(), sensor, button, lamp, dog, pico::say, stop));
}
// guide: end

} // namespace heat_lamp
