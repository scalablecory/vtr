// Makes a style sheet with a light and a dark theme from one color. The compiler works the
// colors out and checks them, so the program only prints the text.
#include <cstdio>
#include <vtr/theme/css.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr auto look = theme::from(0x6d28d9);
constexpr theme::checked<look> colors;

int main() {
  constexpr auto sheet = theme::css_sheet<colors, ground, surface, text, accent, on_accent>;
  std::fwrite(sheet.data(), 1, sheet.size(), stdout);
}
