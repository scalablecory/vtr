// The band with a lot more bass, turned down first so that nothing goes over full scale.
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
  using vtr::contour::orange;
  const auto better =
      vtr::audio::apply(*band, vtr::audio::gain(-vtr::contour::room(orange)), orange);
  if (!better) {
    std::printf("band.wav: %s\n", describe(better.error()));
    return 1;
  }
  if (const auto saved = vtr::wav::save("better.wav", *band); !saved) {
    std::printf("better.wav: %s\n", describe(saved.error()));
    return 1;
  }
}
