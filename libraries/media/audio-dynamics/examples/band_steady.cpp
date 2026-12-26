// What is left of a steady tone in the middle of the band, given to a chain in blocks as a
// sound card gives them: a tone whose answer can be worked out by hand.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio/band.hpp>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

int main() {
  // guide: steady
  audio::chain room{audio::stereo(48000),
                    audio::hold_back(73_Hz, {.q = 1.5, .threshold = -24_dB, .ratio = 10})};
  std::array<float, 2 * 480> block;
  double loudest = 0;
  for (int n = 0; n < 200; ++n) {
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(0.6 * std::sin(6.2832 * 73 * double(n * 480 + i / 2) / 48000));
    room.process(block);
    if (n > 100) // after a second it has settled
      for (const float sample : block)
        loudest = std::max(loudest, std::fabs(double{sample}));
  }
  std::printf("0.60 before, %.2f after\n", loudest);
  // guide: end
}
