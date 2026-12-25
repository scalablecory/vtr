// What an effect's page must not compile with, each with a sentence that says why: `VTR_CASE`
// chooses. Case 0 is a good page. CMakeLists.txt has the words that each other case must show.
#include <span>
#include <tuple>
#include <vtr/audio/rate.hpp>
#include <vtr/audio_effect/effect.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

struct warm {
#if VTR_CASE == 1
  static constexpr vtr::audio_effect::about about{.id = "warm", .name = "Warm", .maker = "Tests"};
#else
  static constexpr vtr::audio_effect::about about{
      .id = "0b6f7c1e-52a4-4d0e-9d0a-3f1f6a2f8c11", .name = "Warm", .maker = "Tests"};
#endif
  double bass = 3;
  bool gentle = true;
#if VTR_CASE == 3
  static constexpr auto knobs = vtr::audio_effect::knobs(&warm::bass, "bass", 4, 6);
#elif VTR_CASE == 4
  static constexpr auto knobs =
      vtr::audio_effect::knobs(&warm::bass, "bass", 0, 6, &warm::gentle, "bass");
#else
  static constexpr auto knobs =
      vtr::audio_effect::knobs(&warm::bass, "bass", 0, 6, &warm::gentle, "gentle");
#endif
  auto effects() const {
#if VTR_CASE == 2
    return std::tuple{[by = bass](double x) noexcept { return x * by; }};
#elif VTR_CASE == 5
    return audio::gain(audio::decibels(bass));
#elif VTR_CASE == 6
    return std::tuple{[](double x) { return x; }};
#elif VTR_CASE == 7
    return std::tuple{audio::to_rate(16_kHz)};
#else
    return std::tuple{audio::gain(audio::decibels(bass)), [](double x) noexcept { return x; }};
#endif
  }
};
VTR_AUDIO_EFFECT(warm)

void turned(vtr::audio_effect::running<warm>& effect) {
#if VTR_CASE == 8
  (void)effect.turn({.knobs = {.gentel = false}});
#else
  (void)effect.turn({.knobs = {.gentle = false}});
#endif
}
