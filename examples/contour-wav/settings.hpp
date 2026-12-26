// What the application is asked for: by a file of settings (config.hpp), or by the web page.
#pragma once
#include <cstdint>
#include <span>
#include <vtr/audio_dynamics/prepare.hpp>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/contour/moving.hpp>

namespace wav_app {
// A peaking equalizer of the user's own: hertz, and decibels at its middle.
struct band {
  double frequency, q, db;
};
// `strength` is from 0 to 1, and `gain_db` turns what comes out. The bands are borrowed.
struct settings {
  vtr::contour::controls knobs{};
  // From -1 to 1: how the bass knob moves by itself (`contour::moving`).
  double movement = 0;
  // Turned down besides, by what the loudest pitch of Contour goes up, so that it has room.
  bool room = false;
  double strength = 1, gain_db = 0;
  vtr::audio_sample::format output = vtr::audio_sample::format::float32;
  vtr::audio_sample::clipping clipping = vtr::audio_sample::clipping::reject;
  std::uint32_t tail_frames = 0;
  std::span<band> bands{};
  vtr::audio_dynamics::config dynamics{};

  [[nodiscard]] vtr::contour::moving moving() const noexcept {
    return {.bass = knobs.bass, .treble = knobs.treble, .movement = movement};
  }
  // What a sample that comes out is multiplied by.
  [[nodiscard]] double gain() const noexcept {
    const double set = vtr::fmath::pow(10, gain_db / 20);
    if (!room)
      return set;
    using vtr::contour::room;
    const double up = (movement == 0 ? room({knobs.bass, knobs.treble}) : room(moving())).factor();
    return set / (1 + strength * (up - 1));
  }
};
} // namespace wav_app
