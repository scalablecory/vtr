// A radio with more bass, for an evening: it is only as soft as its music needs, and lets
// nothing crackle.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <vtr/audio/headroom.hpp>
#include <vtr/audio/limiter.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

namespace {
constexpr struct {
  const char* name;
  double drum, voice; // how high their waves go, 1 being all there is
} evening[]{{"the news", 0, 0.4}, {"a loud song", 0.8, 0.2}, {"the weather", 0, 0.4}};

double wave(double hz, double frame) { return std::sin(6.283185307179586 * hz * frame / 48000); }
} // namespace

int main() {
  // guide: room
  audio::chain radio{audio::mono(48000), audio::low_shelf(200_Hz, 9_dB), audio::headroom{},
                     audio::limiter{}};
  // guide: end
  std::array<float, 960> block; // a fiftieth of a second
  double highest = 0;
  for (const auto& [name, drum, voice] : evening) {
    double softest = 0, loudest = -100; // the voice within a second, in decibels of its own
    for (int n = 0; n < 12 * 50; ++n) {
      const double struck = n % 25 < 5 ? drum : 0; // twice a second, for a tenth of one
      for (std::size_t i = 0; i < block.size(); ++i)
        block[i] = static_cast<float>(struck * wave(50, double(i)) + voice * wave(1000, double(i)));
      radio.process(block);
      double heard = 0; // of the voice, which comes out `delay()` frames later
      for (std::size_t i = 0; i < block.size(); ++i) {
        heard += double(block[i]) * wave(1000, double(i) - double(radio.delay())) / 480;
        highest = std::max(highest, std::fabs(double(block[i])));
      }
      softest = std::min(softest, 20 * std::log10(heard / voice));
      loudest = std::max(loudest, 20 * std::log10(heard / voice));
      if (n % 50 == 49) {
        if (n / 50 == 1 || n / 50 == 11)
          std::printf("%-12s after %2d s: the voice is %4.1f to %4.1f dB softer\n", name,
                      n / 50 + 1, std::fabs(loudest), std::fabs(softest));
        softest = 0;
        loudest = -100;
      }
    }
    for (int n = 0; n < 125; ++n) { // two seconds and a half without a sound
      block = {};
      radio.process(block);
    }
  }
  std::printf("the highest sample of the evening is %.2f\n", highest);
}
