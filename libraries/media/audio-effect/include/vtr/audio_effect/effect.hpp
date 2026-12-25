// An effect for everything that a computer's output plays (decision 0254): what the page of
// an effect includes. knobs.hpp shows the struct, and VTR_AUDIO_EFFECT makes it the effect of
// a DLL that `audio-effect-windows` builds:
//
//   VTR_AUDIO_EFFECT(night)
//
// once in one source file, outside of every namespace.
#pragma once
#include <vtr/audio/chain.hpp>
#include <vtr/audio_effect/detail/table.hpp>
#include <vtr/audio_effect/knobs.hpp>
#include <vtr/audio_effect/running.hpp>

// The version comes from the build (`vtr_audio_effect(... VERSION 1.2)`).
#ifndef VTR_AUDIO_EFFECT_MAJOR
#define VTR_AUDIO_EFFECT_MAJOR 1
#define VTR_AUDIO_EFFECT_MINOR 0
#endif
#define VTR_AUDIO_EFFECT(Effect)                                                                   \
  constinit const vtr::audio_effect::detail::table vtr::audio_effect::detail::the_effect =         \
      vtr::audio_effect::detail::table_of<Effect>(VTR_AUDIO_EFFECT_MAJOR, VTR_AUDIO_EFFECT_MINOR);
