// Contour as an effect of a Windows output (decision 0254): its knobs, for the DLL and for
// every program that turns them.
#pragma once
#include <tuple>
#include <vtr/audio/room.hpp>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/contour/moving.hpp>

struct contour_effect {
  static constexpr vtr::audio_effect::about about{
      .id = "3f1c7a52-9f0e-4b63-8a51-6d0c217e94b8", .name = "Contour", .maker = "vtr"};
  double bass = 0.6;
  double treble = 0;
  double movement = 0; // -1 is deeper as it hits, 0 still, 1 deeper as it rings
  vtr::audio::way room = vtr::audio::way::full;
  // A new knob goes to the end: what is stored counts them. The stops are those of `moving`.
  static constexpr auto knobs = vtr::audio_effect::knobs(
      &contour_effect::bass, "bass", 0, 1, &contour_effect::treble, "treble", 0, 1,
      &contour_effect::movement, "movement", -1, 1,
      vtr::audio_effect::choice<&contour_effect::room>("room", vtr::audio::way_names));
  // Bass and treble in decibels, and a switch `hold`: a stored "5 dB" is not to be read as 1.
  static constexpr unsigned retired_knobs = 3;

  vtr::contour::moving sound() const { return {bass, treble, movement}; }

  // What plays here is often at full scale already, and 15 dB more of its bass or treble would
  // crackle. So all of it is turned down first, by the way that `room` says: with `full` what is
  // raised the most comes out as loud as it came in. There is no limiter of our own behind it:
  // Windows has one (decision 0254 item 10).
  auto effects() const {
    return std::tuple{
        vtr::audio::with_room(sound(), vtr::audio::chosen{room}, vtr::audio::limited_behind{})};
  }
};
