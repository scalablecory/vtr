// Contour as an effect of a Windows output (decision 0254): its knobs, for the DLL and for
// every program that turns them.
#pragma once
#include "turned_down.hpp"

#include <tuple>
#include <vtr/audio/headroom.hpp>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/contour/moving.hpp>

struct contour_effect {
  static constexpr vtr::audio_effect::about about{
      .id = "3f1c7a52-9f0e-4b63-8a51-6d0c217e94b8", .name = "Contour", .maker = "vtr"};
  double bass = 0.6;
  double treble = 0;
  double movement = 0; // -1 is deeper as it hits, 0 still, 1 deeper as it rings
  bool loud = false;   // room as the sound needs it, and not at once for the loudest there is
  // A new knob goes to the end: what is stored counts them. The stops are those of `moving`.
  static constexpr auto knobs = vtr::audio_effect::knobs(
      &contour_effect::bass, "bass", 0, 1, &contour_effect::treble, "treble", 0, 1,
      &contour_effect::movement, "movement", -1, 1, &contour_effect::loud, "loud");
  // Bass and treble in decibels, and a switch `hold`: a stored "5 dB" is not to be read as 1.
  static constexpr unsigned retired_knobs = 3;

  vtr::contour::moving contour() const { return {bass, treble, movement}; }
  // The most that these knobs can need, for a pitch at full scale: for the knobs as they stand,
  // so that who leaves the movement alone does not pay for it.
  vtr::audio::decibels room() const { return vtr::contour::room(contour()); }

  // What plays here is often at full scale already, and 15 dB more of its bass or treble would
  // crackle, or lean on whatever limiter Windows has. So it is turned down first, by all of that
  // room, and what is raised the most comes out as loud as it came in. Or, if it is to be loud,
  // behind Contour and as far as the sound needs it (decision 0264); with nothing raised, not at
  // all. There is no limiter (decision 0254 item 10).
  auto effects() const {
    using vtr::audio::headroom, vtr::audio::decibels;
    constexpr decibels none(0);
    return std::tuple{turned_down{loud ? none : room()}, contour(),
                      loud && room() > none ? headroom{} : headroom{none, none}};
  }
};
