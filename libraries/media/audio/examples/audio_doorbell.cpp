// A doorbell on a small chip: its two notes lie in the flash, at the rate of the loudspeaker, and
// `on_audio` is what the hardware calls when it wants samples.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/audio/player.hpp>
#include <vtr/fmath/fmath.hpp>

namespace audio = vtr::audio;
namespace fmath = vtr::fmath;

// guide: doorbell
constexpr double rate = 16000;

// Made by the compiler: nothing is computed on the chip, and nothing copied to its memory.
struct note {
  std::array<float, 4000> samples{};
  constexpr explicit note(double hz) {
    for (int i = 0; i < 4000; ++i)
      samples[i] = float(0.5 * (1 - i / 4000.0) * fmath::sin(2 * fmath::pi * hz * i / rate));
  }
  constexpr audio::form form() const { return {rate, 1}; }
};
constexpr note ding(660), dong(523);

audio::player<1, audio::same_rate> bell(audio::mono(rate));
static_assert(sizeof(bell) < 512); // bytes: all the memory that it needs

void on_audio(std::span<float> block) noexcept { bell.fill(block); }
// guide: end

int main() {
  std::array<float, 160> block; // a hundredth of a second
  int rings = 0;
  for (int n = 0; n < 60; ++n) {
    if ((n == 0 && !bell.play(ding)) || (n == 20 && !bell.play(dong)))
      return 1;
    rings += bell.playing();
    on_audio(block);
  }
  std::printf("rang for %d hundredths of a second\n", rings);
}
