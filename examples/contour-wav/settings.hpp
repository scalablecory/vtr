// What the application is asked for: by a file of settings (config.hpp), or by the web page.
#pragma once
#include <cstdint>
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
  // Turned down besides, by what the loudest pitch of Contour goes up, so that it has room.
  bool room = false;
  double strength = 1, gain_db = 0;
  vtr::audio_sample::format output = vtr::audio_sample::format::float32;
  vtr::audio_sample::clipping clipping = vtr::audio_sample::clipping::reject;
  std::uint32_t tail_frames = 0;
  std::span<band> bands{};
  vtr::audio_dynamics::config dynamics{};

  // What a sample that comes out is multiplied by.
  [[nodiscard]] double gain() const noexcept {
    const double set = vtr::fmath::pow(10, gain_db / 20);
    if (!room)
      return set;
    const double up = vtr::contour::room({knobs.bass, knobs.treble}).factor();
    return set / (1 + strength * (up - 1));
  }
};
} // namespace wav_app
