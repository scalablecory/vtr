// A radio with five sounds. A press counts at any time, the last one wins, and none clicks.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

int main() {
  // guide: presets
  const struct {
    const char* name;
    audio::filter<> sound;
  } presets[]{{"flat", audio::peak(1_kHz, 0_dB)},
              {"warm", audio::low_shelf(200_Hz, 6_dB)},
              {"voice", audio::peak(2.5_kHz, 8_dB)},
              {"soft", audio::high_shelf(6_kHz, -12_dB)},
              {"radio", audio::band_pass(1_kHz, 0.5)}};

  audio::chain radio{audio::mono(48000), presets[0].sound};
  std::array<float, 48> block; // a thousandth of a second
  float last = 0, step = 0;    // the largest one between two samples: a click has a large one
  for (int n = 0; n < 1000; ++n) {
    if (n % 7 == 0) { // someone cannot decide
      const auto& next = presets[n / 7 % 5];
      if (const auto done = radio.set(next.sound); !done)
        std::printf("%s: %s\n", next.name, describe(done.error()));
    }
    // guide: end
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(0.3 * std::sin(0.03 * double(n * 48 + i)));
    radio.process(block);
    for (const float sample : block) {
      step = std::max(step, std::fabs(sample - last));
      last = sample;
    }
  }
  std::printf("largest step %.3f; in the sound itself %.3f\n", double(step), 0.3 * 0.03);
}
