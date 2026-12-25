// Music that makes room while someone speaks: one sound turns another one down.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

int main() {
  // guide: duck
  audio::chain music{audio::stereo(48000), audio::duck{.by = 12_dB}};
  const auto mix = [&](std::array<float, 960>& block, const std::array<float, 480>& voice) {
    music.process(block, voice); // the music, and what it makes room for
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] += voice[i / 2];
  };
  // guide: end

  std::array<float, 960> block; // 10 ms in stereo
  std::array<float, 480> voice; // the same time, one microphone
  float largest = 0;
  for (int n = 0; n < 600; ++n) {
    const bool speaks = n >= 100 && n < 300;
    for (int i = 0; i < 480; ++i) {
      const double t = (n * 480 + i) / 48000.0;
      block[2 * i] = block[2 * i + 1] = float(0.4 * std::sin(2000 * t));
      voice[i] = speaks ? float(0.3 * std::sin(1100 * t) * std::sin(12 * t)) : 0;
    }
    if (n % 50 == 25) {
      auto alone = block;
      auto listen = music; // a copy hears the next 10 ms, and `music` does not notice
      listen.process(alone, voice);
      std::printf("%.2f s  music %5.1f dB%s\n", n / 100.0,
                  20 * std::log10(std::ranges::max(alone) / 0.4) + 0.0, speaks ? "  voice" : "");
    }
    mix(block, voice);
    largest = std::max(largest, std::ranges::max(block));
  }
  return largest < 1 ? 0 : 1;
}
