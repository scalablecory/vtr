// The tank of rp2350_tank.hpp on a PC: a model of the chip's PIO runs the program step by
// step, and `seen` reads the wire as the lights would.
#include "rp2350_tank.hpp"

#include <cstddef>
#include <cstdio>
#include <vector>
#include <vtr/rp2350/testing/pio_model.hpp> // the model: only this file needs it

constexpr std::uint8_t pin = 2;

// Every light the wire told a color, as one letter: Blue, Red or - for dark.
void seen(const vtr::rp2350::testing::pio_model& chip) {
  const std::vector<std::uint64_t> up = chip.rises(pin), down = chip.falls(pin);
  std::uint32_t bits = 0;
  for (std::size_t i = 0; i < down.size(); ++i) {
    const bool one = down[i] - up[i] > 90; // cycles of the 150 MHz clock: longer than 0.6 us
    bits = bits << 1 | (one ? 1u : 0u);
    if (i % 24 == 23) {
      const bool red = (bits >> 8 & 0xff) != 0, blue = (bits & 0xff) != 0;
      std::putchar(red ? 'R' : blue ? 'B' : '-');
    }
  }
  std::putchar('\n');
}

int main() {
  for (const int percent : {80, 45, 6}) {
    vtr::rp2350::testing::pio_model chip;
    tank::pio::block block(chip.s.bus());
    tank::strip lights(block);
    if (!lights.start(pin))
      return 1;
    for (int i = 0; i < tank::lights; ++i)
      while (!lights.send(tank::light_for(percent, i)))
        chip.run(150); // the queue is full: let a microsecond go by
    chip.run(150 * 200);
    std::printf("%2d%%: ", percent);
    seen(chip);
  }
}
