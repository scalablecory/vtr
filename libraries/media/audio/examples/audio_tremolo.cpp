// An effect that the library does not have: a guitar amplifier's tremolo, which turns the
// volume up and down four times a second.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <span>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

// guide: tremolo
class tremolo {
public:
  // Once, when the chain is made.
  void start(double rate, unsigned channels) noexcept {
    step_ = 2 * std::numbers::pi * 4 / rate;
    channels_ = channels;
  }
  // For each piece: whole frames, left and right side by side.
  void process(std::span<double> frames) noexcept {
    for (; !frames.empty(); frames = frames.subspan(channels_)) {
      const double volume = 0.7 + 0.3 * std::sin(turn_);
      for (double& sample : frames.first(channels_))
        sample *= volume;
      turn_ = std::fmod(turn_ + step_, 2 * std::numbers::pi);
    }
  }

private:
  double step_ = 0, turn_ = 0;
  unsigned channels_ = 1;
};
// guide: end

int main() {
  // guide: amplifier
  audio::chain amplifier{audio::stereo(48000), audio::high_pass(60_Hz), tremolo{},
                         audio::gain(-3_dB)};
  // guide: end
  std::puts("how loud a steady tone is, forty times a second:");
  std::array<float, 2 * 1200> block; // a fortieth of a second
  for (int n = 0; n < 10; ++n) {
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(0.5 * std::sin(0.0288 * double(n * 1200 + i / 2)));
    amplifier.process(block);
    const int loud = int(100 * *std::max_element(block.begin(), block.end()));
    std::printf("%.*s\n", loud, "****************************************");
  }
}
