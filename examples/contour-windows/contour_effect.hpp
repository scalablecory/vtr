// Contour as an effect of a Windows output (decision 0254): its knobs, for the DLL and for
// every program that turns them.
#pragma once
#include <vtr/audio/effects.hpp>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/contour/enhancer.hpp>

struct contour_effect {
  static constexpr vtr::audio_effect::about about{
      .id = "3f1c7a52-9f0e-4b63-8a51-6d0c217e94b8", .name = "Contour", .maker = "vtr"};
  double bass = 0.6;
  double treble = 0;
  // A new knob goes to the end: what is stored counts them. The stops are the enhancer's own.
  static constexpr auto knobs = vtr::audio_effect::knobs(&contour_effect::bass, "bass", 0, 1,
                                                         &contour_effect::treble, "treble", 0, 1);
  // Bass and treble in decibels, and a switch `hold`: a stored "5 dB" is not to be read as 1.
  static constexpr unsigned retired_knobs = 3;

  // By how much all of the sound is turned down before the bass and the treble are raised.
  vtr::audio::decibels room() const { return vtr::contour::room({bass, treble}); }

  // What plays here is often at full scale already, and 15 dB more of its bass or treble would
  // crackle, or lean on whatever limiter Windows has. So it is turned down first, and what is
  // raised the most comes out as loud as it came in. There is no limiter (decision 0254 item 10).
  auto effects() const {
    return std::tuple{vtr::audio::gain(-room()), vtr::contour::enhancer{bass, treble}};
  }
};
