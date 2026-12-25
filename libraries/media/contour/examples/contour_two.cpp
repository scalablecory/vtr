// Contour in stereo with two bands held back, the deep bass and the body above it, and one
// of them held less while the music plays.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio/band.hpp>
#include <vtr/audio/chain.hpp>
#include <vtr/contour/enhancer.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

// How high the tone of `hz` stands in a block of stereo, in dB.
double level(std::span<const float> block, double hz) {
  double across = 0, up = 0;
  for (std::size_t i = 0; i < block.size() / 2; ++i) {
    across += block[2 * i] * std::cos(6.283185307 * hz * double(i) / 48000);
    up += block[2 * i] * std::sin(6.283185307 * hz * double(i) / 48000);
  }
  return 20 * std::log10(std::hypot(across, up) * 4 / double(block.size()));
}

int main() {
  // guide: two
  audio::chain sound{audio::stereo(48000), vtr::contour::enhancer{.bass_db = 5},
                     audio::hold_back(60_Hz, {.threshold = -20_dB, .ratio = 3}),
                     audio::hold_back(240_Hz, {.threshold = -20_dB, .ratio = 3})};
  // guide: end

  const auto play = [&](const char* what) { // a second of a deep tone and one above it
    std::array<float, 2 * 4800> block;
    for (int count = 0; count < 10; ++count) {
      for (int i = 0; i < 4800; ++i) {
        const double t = 6.283185307 * i / 48000.0;
        block[2 * i] = block[2 * i + 1] = float(0.4 * std::sin(60 * t) + 0.4 * std::sin(240 * t));
      }
      sound.process(block);
    }
    std::printf("%-15s 60 Hz %5.1f dB, 240 Hz %5.1f dB\n", what, level(block, 60),
                level(block, 240));
  };
  // guide: knob
  play("both held");
  if (!sound.set<2>(audio::hold_back(240_Hz, {.threshold = -20_dB, .ratio = 1.5})))
    return 1;
  play("the body less");
  // guide: end
}
