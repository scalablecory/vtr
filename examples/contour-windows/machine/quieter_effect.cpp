// quieter_effect.dll: 6 dB down and nothing else, so that a recording of an output shows
// whether Windows runs an effect of ours (decision 0254, step 5). For the virtual machine of
// tools/winvm only.
#include <vtr/audio/effects.hpp>
#include <vtr/audio_effect/effect.hpp>

struct quieter {
  static constexpr vtr::audio_effect::about about{
      .id = "5b0e6c0a-6d3f-4b0c-8e0d-3c1d7a7e5a01", .name = "Quieter by 6 dB", .maker = "vtr test"};
  double down = 6; // decibels
  static constexpr auto knobs = vtr::audio_effect::knobs(&quieter::down, "down", 0, 24);

  auto effects() const { return std::tuple{vtr::audio::gain(vtr::audio::decibels(-down))}; }
};

VTR_AUDIO_EFFECT(quieter)
