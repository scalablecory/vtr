// The band made better: 5 dB of bass, 4 of treble, and the bass held back where it is loud.
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/wav/file.hpp>

int main() {
  auto band = vtr::wav::load("band.wav");
  if (!band) {
    std::printf("band.wav: %s\n", describe(band.error()));
    return 1;
  }
  const auto better =
      vtr::audio::apply(*band, vtr::contour::enhancer{.bass_db = 5, .treble_db = 4, .hold = true});
  if (!better) {
    std::printf("band.wav: %s\n", describe(better.error()));
    return 1;
  }
  if (const auto saved = vtr::wav::save("better.wav", *band); !saved) {
    std::printf("better.wav: %s\n", describe(saved.error()));
    return 1;
  }
}
