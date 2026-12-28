// The lights of a crossing: three lamps on a Pico 2. pico2_crossing.cpp runs them on a simulated
// board, pico2_crossing_board.cpp on a real one.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/time/time.hpp>

namespace crossing {

namespace pico = vtr::pico2;
using vtr::time::seconds;

// Each lamp with a resistor between its pin and ground. The red one is lit from the start on.
constexpr auto red = pico::output<18, pico::high>;
constexpr auto yellow = pico::output<17>;
constexpr auto green = pico::output<16>;
constexpr pico::parts wires(red, yellow, green);

// `rounds` times red, red and yellow, green, yellow, and then red.
vtr::task<void> run(auto& computer, int rounds) {
  auto& time = computer.time();
  for (int n = 0; n < rounds; ++n) {
    co_await time.sleep_for(seconds(4));
    computer[yellow].write(true);
    co_await time.sleep_for(seconds(1));
    computer[red].write(false);
    computer[yellow].write(false);
    computer[green].write(true);
    co_await time.sleep_for(seconds(4));
    computer[green].write(false);
    computer[yellow].write(true);
    co_await time.sleep_for(seconds(1));
    computer[yellow].write(false);
    computer[red].write(true);
  }
}

} // namespace crossing
