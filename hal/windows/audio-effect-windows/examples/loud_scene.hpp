// The loud scene of a film, for the programs that try night.dll.
#pragma once
#include <cmath>
#include <vector>
#include <vtr/audio_effect/testing/engine.hpp>

// Plays a second of a loud tone, and returns how loud it comes out at its end, in decibels.
inline double loud_scene(vtr::audio_effect::testing::engine& engine) {
  float most = 0;
  std::vector<float> block(2 * 480);
  for (int n = 0, frame = 0; n < 100; ++n) {
    for (std::size_t i = 0; i < block.size(); i += 2, ++frame)
      block[i] = block[i + 1] = 0.9F * std::sin(0.13089969F * static_cast<float>(frame % 48));
    engine.process(block);
    if (n == 95)
      most = 0;
    for (const float sample : block)
      most = std::fmax(most, std::fabs(sample));
  }
  return 20 * std::log10(most);
}
