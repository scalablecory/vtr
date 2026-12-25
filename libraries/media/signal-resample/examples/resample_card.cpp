// Music at 44100 samples a second on a sound card at 48000, which asks for 480 at a time.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/signal_resample/resampler.hpp>

int main() {
  std::vector<float> music(44100 / 10); // a tenth of a second, one channel
  for (int i = 0; i < std::ssize(music); ++i)
    music[i] = float(0.5 * std::sin(0.0627 * i));

  // guide: card
  vtr::signal_resample::resampler<1> converter(44100, 48000);
  std::span<const float> left(music);
  const auto callback = [&](std::span<float> block) { // from the sound card
    const auto step = converter.process(left, block);
    left = left.subspan(step.taken);
    const auto given = step.given + converter.end(block.subspan(step.given));
    std::ranges::fill(block.subspan(given), 0.0f); // the music is over
    return given;
  };
  // guide: end

  std::vector<float> block(480);
  std::size_t all = 0;
  for (int n = 0; n < 11; ++n) {
    const auto need = converter.needed(block.size());
    const auto before = left.size();
    const auto given = callback(block);
    all += given;
    if (n < 3 || n > 8)
      std::printf("block %2d: needs %llu, takes %zu, gives %zu\n", n,
                  static_cast<unsigned long long>(need), before - left.size(), given);
  }
  std::printf("%zu became %zu, %.2f ms ahead\n", music.size(), all,
              1000 * converter.window_seconds());
}
