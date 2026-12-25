// Records stereo at 24 bits, block by block, without knowing how long it will last. The
// microphone is a tone that drifts from left to right.
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

constexpr int rate = 96000;

// Fills one block, left and right in turn; false when the recording is over.
bool record(int block, std::array<float, 1024>& samples) {
  for (int i = 0; i < 512; ++i) {
    const double t = double(block * 512 + i) / rate;
    const double tone = 0.5 * std::sin(2 * std::numbers::pi * 440 * t);
    samples[2 * i] = float(tone * (1 - t));
    samples[2 * i + 1] = float(tone * t);
  }
  return block < 180;
}

int main() {
  // guide: record
  auto take = wav::create("take.wav", wav::stereo(rate), {.format = wav::pcm24});
  if (!take) {
    std::printf("take.wav: %s\n", describe(take.error()));
    return 1;
  }
  std::array<float, 1024> samples;
  for (int block = 0; record(block, samples); ++block)
    if (const auto written = take->write(samples); !written) {
      std::printf("the recording stops: %s\n", describe(written.error()));
      break;
    }
  const auto saved = take->finish();
  // guide: end
  if (!saved) {
    std::printf("take.wav: %s\n", describe(saved.error()));
    return 1;
  }
  std::printf("take.wav: %.2f seconds, stereo, 24 bits\n", double(saved->frames) / rate);
}
