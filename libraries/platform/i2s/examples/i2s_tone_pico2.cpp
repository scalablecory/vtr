// The tone of i2s_tone.hpp on a Raspberry Pi Pico 2 with an amplifier such as the MAX98357A.
// Compiled by a test, and run on a simulated board by tests/i2s_pico2_test.cpp. It has not run on
// a real one.
#include "i2s_tone.hpp"

#include <vtr/pico2/computer.hpp>

int tone_on_pico2();

// guide: tone_pico2
namespace pico = vtr::pico2;

static std::byte memory[sound_bytes];
// DIN on GPIO 20, BCLK on 18, and LRC on the one after it, 19.
static pico::computer computer(pico::i2s_out<20, 18>);

// Plays for ever, and gives back how often it was late when somebody stops it.
int tone_on_pico2() {
  int gaps = 0;
  auto [sound] = computer.start();
  computer.run(play_a440(sound, memory, gaps));
  return gaps;
}
// guide: end
