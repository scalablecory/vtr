// The effects that the tests run, and a sound for them.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <vector>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio_effect/effect.hpp>

namespace audio_effect_test {
namespace audio = vtr::audio;
using namespace vtr::audio::literals;

// Two knobs of each kind, a filter that has to settle, and no delay.
struct tint {
  static constexpr vtr::audio_effect::about about{
      .id = "0123abCD-4567-89ef-0011-223344556677", .name = "Tint", .maker = "Tests"};
  double louder = 6; // decibels
  bool thin = true;
  double at = 200; // Hz
  static constexpr auto knobs = vtr::audio_effect::knobs(
      &tint::louder, "louder", -12, 12, &tint::thin, "thin", &tint::at, "at", 100, 1000);
  auto effects() const {
    return std::tuple{audio::high_pass(audio::hertz(thin ? at : 20)),
                      audio::gain(audio::decibels(louder))};
  }
};
// A delay, by the limiter.
struct held {
  static constexpr vtr::audio_effect::about about{
      .id = "0123abcd-4567-89ef-0011-223344556678", .name = "Held", .maker = "Tests"};
  double ceiling = -6;
  static constexpr auto knobs = vtr::audio_effect::knobs(&held::ceiling, "ceiling", -20, 0);
  auto effects() const { return std::tuple{audio::limiter{.ceiling = audio::decibels(ceiling)}}; }
};

inline std::vector<float> noise(std::size_t samples, float level = 0.5F) {
  std::vector<float> made(samples);
  std::uint32_t state = 1;
  for (float& sample : made) {
    state = state * 1664525u + 1013904223u;
    sample = static_cast<float>(static_cast<std::int32_t>(state)) * 0x1p-31F * level;
  }
  return made;
}
inline float peak(std::span<const float> of) {
  float most = 0;
  for (const float sample : of)
    most = sample > most ? sample : -sample > most ? -sample : most;
  return most;
}
} // namespace audio_effect_test
