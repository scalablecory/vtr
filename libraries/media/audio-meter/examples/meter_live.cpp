// The numbers that a studio watches, one call for each block that a sound card brings.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_meter/loudness.hpp>
#include <vtr/audio_meter/true_peak.hpp>

namespace meters = vtr::audio_meter;

int main() {
  const auto form = meters::stereo(48000);
  meters::loudness loudness(form);
  meters::true_peak peak(form);

  std::array<float, 2 * 480> block; // a hundredth of a second
  for (int n = 0; n < 1000; ++n) {
    // A tone that swells and falls, and a pause from second 6 to 8.
    const double size = n >= 600 && n < 800 ? 0 : 0.3 + 0.25 * std::sin(0.02 * n);
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(size * std::sin(0.13 * double(n * 480 + i / 2)));

    // guide: watch
    loudness.process(block);
    peak.process(block);
    if (n % 200 != 199)
      continue;
    const auto now = loudness.momentary(), whole = loudness.integrated();
    if (now && whole)
      std::printf("%2d s: now %6.1f LUFS, all of it %5.1f LUFS, peak %4.1f dB\n", (n + 1) / 100,
                  now->value, whole->value, peak.read().value);
    // guide: end
  }
}
