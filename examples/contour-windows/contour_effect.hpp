// Contour as an effect of a Windows output (decision 0254): its knobs, for the DLL and for
// every program that turns them.
#pragma once
#include <vtr/audio_effect/effect.hpp>
#include <vtr/contour/enhancer.hpp>

struct contour_effect {
  static constexpr vtr::audio_effect::about about{
      .id = "3f1c7a52-9f0e-4b63-8a51-6d0c217e94b8", .name = "Contour", .maker = "vtr"};
  double bass = 5;   // decibels at 60 Hz
  double treble = 4; // decibels at 16 kHz
  bool hold = false; // whether loud bass is held back
  // A new knob goes to the end: what is stored counts them. The stops are the enhancer's own.
  static constexpr auto knobs =
      vtr::audio_effect::knobs(&contour_effect::bass, "bass", -11.7, 5.5, &contour_effect::treble,
                               "treble", 0, 6.4, &contour_effect::hold, "hold");

  // Without a limiter: Windows has one behind the effects, by public notes, and one of ours
  // would work at every volume (decision 0254 item 10).
  auto effects() const {
    return std::tuple{vtr::contour::enhancer{.bass_db = bass, .treble_db = treble, .hold = hold}};
  }
};
