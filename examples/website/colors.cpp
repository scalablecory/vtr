// The website's colors: a theme from one color, checked when this file compiles, and printed
// as a style sheet for make_site.py.
#include <cstdio>
#include <vtr/theme/css.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

// The orange of experimental aircraft and space suits.
constexpr auto look = theme::from(0xff4f00);
constexpr theme::checked<look> colors;

int main() {
  constexpr auto sheet =
      theme::css_sheet<colors, ground, surface, raised, border, outline, text, text_soft, accent,
                       on_accent, accent_hover, accent_text, accent_tint, second, on_second, focus>;
  std::fwrite(sheet.data(), 1, sheet.size(), stdout);
}
