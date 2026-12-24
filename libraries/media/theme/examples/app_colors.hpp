// The colors of the program, for all its files. The theme is in app_colors.cpp.
#pragma once

#include <cstdint>

struct app_colors {
  std::uint32_t ground, text, accent, on_accent, failed, on_failed; // 0xrrggbb
  std::uint32_t lane[4];                                            // to draw on the ground
};
extern const app_colors day_colors, night_colors;
