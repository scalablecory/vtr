// A Raspberry Pi Pico 2 that does what you type: its lamp, and the temperature of its chip.
// pico2_answers.cpp runs it on a simulated board, pico2_answers_board.cpp on a real one.
#pragma once

#include <vtr/charconv/floating.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>

namespace answers {

namespace pico = vtr::pico2;

// All that the program uses of the board.
constexpr pico::parts wires(pico::led, pico::temperature, pico::usb_text);

vtr::task<void> say_temperature(auto& chip) {
  const auto degrees = co_await chip.read_celsius();
  if (degrees)
    pico::say("The chip has ", vtr::charconv::fixed(*degrees, 0), " degrees Celsius.");
  else
    pico::say(describe(degrees.error()));
}

vtr::task<void> answer(auto& lamp, auto& chip, auto& text) {
  for (;;) {
    const auto line = co_await text.read_line();
    if (line == "lamp on") {
      lamp.write(true);
      pico::say("The lamp is on.");
    } else if (line == "lamp off") {
      lamp.write(false);
      pico::say("The lamp is off.");
    } else if (line == "temperature") {
      co_await say_temperature(chip);
    } else {
      pico::say("Type lamp on, lamp off, or temperature.");
    }
  }
}

void run(auto& computer) {
  auto [lamp, chip, text] = computer.start(); // in the order of the list
  computer.run(answer(lamp, chip, text));
}

} // namespace answers
