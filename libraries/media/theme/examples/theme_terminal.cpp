// Shows which codes give a terminal the theme's colors, for each of the three kinds there are.
#include <cstdio>
#include <vtr/theme/checked.hpp>
#include <vtr/theme/terminal.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr auto look = theme::from(0x6d28d9);
constexpr theme::checked<look, theme::dark> night;

// guide: codes
// Prints what goes between "\x1b[" and "m" to write in a color.
void print_codes(theme::hex color) {
  const unsigned red = color.code >> 16, green = color.code >> 8 & 255, blue = color.code & 255;
  std::printf("  with 24 bits    38;2;%u;%u;%u\n", red, green, blue);
  std::printf("  with 256 colors 38;5;%d\n", theme::terminal256(color));
  const int n = theme::nearest(color, theme::xterm16);
  std::printf("  with 16 colors  %d\n", n < 8 ? 30 + n : 82 + n);
}
// guide: end

int main() {
  std::puts("passed");
  print_codes(night[success_text]);
  std::puts("failed");
  print_codes(night[danger_text]);
}
