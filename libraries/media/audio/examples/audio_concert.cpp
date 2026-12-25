// The same for a concert that is longer than the memory is large. Writes 16 bits, for a
// player that knows nothing else.
#include <cstdio>
#include <span>
#include <vtr/audio/chain.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
namespace wav = vtr::wav;
using namespace vtr::audio::literals;

int main() {
  auto concert = wav::open("concert.wav");
  if (!concert) {
    std::printf("concert.wav: %s\n", describe(concert.error()));
    return 1;
  }

  // guide: chain
  auto clean = audio::chain_for(*concert, audio::high_pass<4>(30_Hz), audio::notch(50_Hz, 10),
                                audio::high_shelf(8_kHz, 2_dB));
  if (!clean) { // "the high shelf at 8000 Hz needs more than 16000 samples a second, ..."
    std::printf("concert.wav: %s\n", describe(clean.error()));
    return 1;
  }
  const auto saved = wav::save("clean.wav", *concert, {.format = wav::pcm16},
                               [&](std::span<float> block) { clean->process(block); });
  // guide: end
  if (!saved) {
    std::printf("clean.wav: %s\n", describe(saved.error()));
    return 1;
  }
  std::printf("clean.wav: %.1f seconds\n", double(saved->frames) / concert->rate());
  if (saved->cut_off)
    std::puts("concert.wav ends too early: clean.wav has what was there");
  if (saved->clipped > 0)
    std::printf("%llu samples were too loud and are cut\n", (unsigned long long)saved->clipped);
}
