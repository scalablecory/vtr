// A first program for a Raspberry Pi Pico 2: its lamp blinks, and the computer at its USB cable
// reads about it. pico2_hello.cpp runs it on a simulated board, pico2_hello_board.cpp on a real
// one.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/time/time.hpp>

namespace hello {

namespace pico = vtr::pico2;

// All that the program uses of the board: its lamp, and the cable that powers it.
constexpr pico::parts wires(pico::led, pico::usb_text);

vtr::task<void> blink(auto& time, auto& lamp) {
  for (;;) {
    lamp.write(true);
    pico::say("The lamp is on.");
    co_await time.sleep_for(vtr::time::seconds(1));

    lamp.write(false);
    pico::say("The lamp is off.");
    co_await time.sleep_for(vtr::time::seconds(1));
  }
}

void run(auto& computer) {
  auto [lamp, text] = computer.start(); // in the order of the list
  computer.run(blink(computer.time(), lamp));
}

} // namespace hello
