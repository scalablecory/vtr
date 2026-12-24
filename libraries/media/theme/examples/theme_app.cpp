// A program of two files, with its theme in the other one: this one knows five numbers and
// four more, and compiles as fast as if there were no theme.
#include "app_colors.hpp"
#include <cstdio>

int main(int argc, char**) {
  const app_colors& now = argc > 1 ? day_colors : night_colors;
  std::printf("ground #%06x, text #%06x\n", static_cast<unsigned>(now.ground),
              static_cast<unsigned>(now.text));
  for (const std::uint32_t each : now.lane)
    std::printf("lane #%06x\n", static_cast<unsigned>(each));
}
