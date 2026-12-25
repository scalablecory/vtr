// A voice on an old telephone, and a knob between the voice and the telephone. `play` is
// what a sound card calls for each block: it does not allocate, lock or throw.
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

std::atomic<float> knob = 1; // another thread turns it, from 0 to 1

audio::chain telephone{audio::stereo(48000), audio::high_pass(300_Hz), audio::low_pass(3.4_kHz),
                       [](double x) noexcept { return x / (1 + std::fabs(x)); }, // the carbon
                       audio::gain(6_dB)};

void play(std::span<float> block) noexcept {
  telephone.set_strength(knob); // glides there
  telephone.process(block);
}

int main() {
  std::array<float, 2 * 480> block;
  for (int n = 0; n < 100; ++n) {
    if (n == 50)
      knob = 0.5F;
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(0.5 * std::sin(0.02 * double(n * 480 + i / 2)));
    play(block);
  }
  std::printf("left %.2f, right %.2f\n", double(block[958]), double(block[959]));
}
