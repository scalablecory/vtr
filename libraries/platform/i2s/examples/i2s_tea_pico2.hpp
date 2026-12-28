// The timer of i2s_tea.hpp on a Raspberry Pi Pico 2: what it uses of the board, and its program.
// i2s_tea_pico2.cpp has it for the board, and tests/i2s_pico2_test.cpp runs it on a simulated one.
// It has not run on a board.
#pragma once

#include "i2s_tea.hpp"

#include <array>
#include <vtr/pico2/computer.hpp>

namespace tea {

// guide: tea_pico2
namespace pico = vtr::pico2;

// An amplifier has DIN on GPIO 20, BCLK on 18 and LRC on 19. The button is between GPIO 4 and
// ground, and the lamp is the board's own.
constexpr auto speaker = pico::i2s_out<20, 18>;
constexpr pico::parts wires(speaker, pico::input<4>, pico::led);

// 20 ms of sound: the program has 10 ms to make the next 10.
inline std::array<std::byte, i2s::bytes_for(vtr::time::milliseconds(20), speaker.form)> memory;

void run(auto& computer) {
  auto [sound, button, lamp] = computer.start(); // in the order of the list
  computer.run(timer(computer.time(), button, lamp, sound, memory, vtr::time::seconds(4 * 60)));
}
// guide: end

} // namespace tea
