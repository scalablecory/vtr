// vendor_effect.dll: 3 dB down, in the part of the effect that a sound card's maker brings. With
// quieter_effect.dll beside it, 9, 6, 3 or 0 dB say which of the two Windows runs (decision
// 0254, step 7). For the virtual machine of tools/winvm only.
#include <vtr/audio/effects.hpp>
#include <vtr/audio_effect/effect.hpp>

struct vendor {
  static constexpr vtr::audio_effect::about about{
      .id = "5b0e6c0a-6d3f-4b0c-8e0d-3c1d7a7e5a02", .name = "Vendor by 3 dB", .maker = "vtr test"};
  double down = 3; // decibels
  static constexpr auto knobs = vtr::audio_effect::knobs(&vendor::down, "down", 0, 24);

  auto effects() const { return std::tuple{vtr::audio::gain(vtr::audio::decibels(-down))}; }
};

VTR_AUDIO_EFFECT(vendor)
