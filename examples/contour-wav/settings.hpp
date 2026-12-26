// What the application is asked for: by a file of settings (config.hpp), or by the web page.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/audio_dynamics/prepare.hpp>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/contour/enhancer.hpp>

namespace wav_app {
// A peaking equalizer of the user's own: hertz, and decibels at its middle.
struct band {
  double frequency, q, db;
};
// `strength` is from 0 to 1, and `gain_db` turns what comes out. The bands are borrowed.
struct settings {
  vtr::contour::controls knobs{};
  // The knobs in decibels, which then count instead of `knobs`. Its `hold` is in `dynamics`.
  std::optional<vtr::contour::enhancer> listener{};
  double strength = 1, gain_db = 0;
  vtr::audio_sample::format output = vtr::audio_sample::format::float32;
  vtr::audio_sample::clipping clipping = vtr::audio_sample::clipping::reject;
  std::uint32_t tail_frames = 0;
  std::span<band> bands{};
  vtr::audio_dynamics::config dynamics{};

  void take(const vtr::contour::enhancer& how) noexcept {
    listener = how;
    if (how.hold)
      dynamics = vtr::audio::config_of(vtr::contour::held_bass());
  }
};
} // namespace wav_app
