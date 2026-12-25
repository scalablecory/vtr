// A telephone call for a sound card: 8000 samples a second come in, 48000 go out, and `play` is
// what the card calls when it wants its next 480.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/rate.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

// What has come over the line: here somebody whistles at 1000 Hz, much too loud.
int arrived = 0;
float next_sample() { return float(1.8 * std::sin(6.283185307179586 / 8 * arrived++)); }

// guide: call
audio::chain call{audio::mono(8000), audio::high_pass(300_Hz), audio::to_rate(48_kHz),
                  audio::limiter{}};

void play(std::span<float, 480> block) noexcept {
  // 80 samples each time, and for the first block `window_seconds()` more, which is 128.
  std::array<float, 80 + 128> heard;
  const auto voice = std::span(heard).first(call.needed(block.size()));
  for (float& sample : voice)
    sample = next_sample();
  call.process(voice, block);
}
// guide: end

int main() {
  std::array<float, 480> block;
  for (int n = 0; n < 100; ++n) {
    const int before = arrived;
    play(block);
    if (n < 3)
      std::printf("block %d took %d samples\n", n, arrived - before);
  }
  float peak = 0;
  for (const float sample : block)
    peak = std::fmax(peak, std::fabs(sample));
  std::printf("after a second: %.1f dB, %.1f ms ahead\n", 20 * std::log10(double(peak)),
              1000 * call.window_seconds());
}
