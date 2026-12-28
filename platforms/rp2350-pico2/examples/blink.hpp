// The first program: what it uses of the board, and what it does. blink.cpp runs it on a Pico 2,
// and a test on a simulated one.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/time/time.hpp>

namespace blink {

namespace pico = vtr::pico2;
using namespace vtr::time;

// All that the program uses of the board.
constexpr pico::parts wires(pico::led);

// The lamp changes twice in a second, for ever.
vtr::task<void> program(auto& time, auto& lamp) {
  for (;;) {
    lamp.toggle();
    co_await time.sleep_for(milliseconds(500));
  }
}

} // namespace blink
