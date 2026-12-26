// `contour install` and `contour remove`: what a listener reads and is asked before anything
// changes, and what they are told afterwards. For contour_command.cpp.
#pragma once
#include "contour_command.hpp"

namespace contour_command {
// Whether `install` would take this output, and why not: one line, by the same looks as
// `install`'s. It only reads, and needs no rights. Throws: `std::bad_alloc`.
[[nodiscard]] std::string prospect(const vtr::audio_effect::output&, computer& on);
// `asks`: whether the listener is asked first. Both throw `std::bad_alloc`.
[[nodiscard]] answer install(const vtr::audio_effect::output&, bool asks, computer& on);
[[nodiscard]] answer remove(bool asks, computer& on);
} // namespace contour_command
