// `contour install` and `contour remove`: what a listener reads and is asked before anything
// changes, and what they are told afterwards. For contour_command.cpp.
#pragma once
#include "contour_command.hpp"

namespace contour_command {
// `asks`: whether the listener is asked first. Both throw `std::bad_alloc`.
[[nodiscard]] answer install(const vtr::audio_effect::output&, bool asks, computer& on);
[[nodiscard]] answer remove(bool asks, computer& on);
} // namespace contour_command
