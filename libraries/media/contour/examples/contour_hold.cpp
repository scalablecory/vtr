// More bass while the music is soft, and no boom when it gets loud: a deep tone at five
// levels, without `hold` and with it.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/contour/enhancer.hpp>

// How much louder the tone comes out, in dB.
double gained(vtr::contour::enhancer how, double height) {
  vtr::audio::chain sound{vtr::audio::mono(48000), how};
  std::array<float, 480> block;
  double loudest = 0;
  for (int count = 0; count < 200; ++count) {
    for (int i = 0; i < 480; ++i)
      block[i] = float(height * std::sin(377.0 * (count * 480 + i) / 48000));
    sound.process(block);
    if (count >= 100) // it has settled
      for (const float sample : block)
        loudest = std::max(loudest, std::fabs(double(sample)));
  }
  return 20 * std::log10(loudest / height);
}

int main() {
  std::puts("the bass   more bass   and held");
  for (const int in_db : {-40, -30, -20, -10, 0}) {
    const double height = std::pow(10, in_db / 20.0);
    std::printf("%5d dB   %+6.1f dB  %+6.1f dB\n", in_db, gained({.bass_db = 5}, height),
                gained({.bass_db = 5, .hold = true}, height));
  }
}
