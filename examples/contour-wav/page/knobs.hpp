// What a visitor of the page sets, for the player (live.hpp) and the saved file (visitor.hpp).
#pragma once
#include <vtr/contour/enhancer.hpp>

namespace wav_app {
// `strength` is from 0 to 1.
struct knobs {
  double strength = 1;
  vtr::contour::enhancer enhancer{};
};
} // namespace wav_app
