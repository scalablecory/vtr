// Films at night: loud scenes softer, and less bass for the neighbours.
#pragma once
#include <vtr/audio/limiter.hpp>
#include <vtr/audio_effect/effect.hpp>

struct night {
  static constexpr vtr::audio_effect::about about{
      .id = "0b6f7c1e-52a4-4d0e-9d0a-3f1f6a2f8c11", // make a new one: uuidgen
      .name = "Night",
      .maker = "Example"};
  double hold = 12; // decibels
  bool less_bass = true;
  static constexpr auto knobs =
      vtr::audio_effect::knobs(&night::hold, "hold", 0, 24, &night::less_bass, "less-bass");

  auto effects() const {
    namespace audio = vtr::audio;
    return std::tuple{audio::high_pass(audio::hertz(less_bass ? 80 : 20)),
                      audio::compressor{.threshold = audio::decibels(-10 - hold), .ratio = 4},
                      audio::limiter{.ceiling = audio::decibels(-1)}};
  }
};
