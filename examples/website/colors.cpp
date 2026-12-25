// The website's colors: a theme from one color, checked when this file compiles, and printed as
// colors.css, which the site carries and this program's test compares.
#include <cstdio>
#include <vtr/theme/css.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

// The orange of experimental aircraft and space suits.
constexpr auto look = theme::from(0xff4f00)
                          .require(theme::contrast(text, accent_tint))
                          .require(theme::contrast(text, warning_tint));
constexpr theme::checked<look> colors;

int main() {
  constexpr auto sheet = theme::css_sheet<colors, ground, surface, raised, border, outline, text,
                                          text_soft, accent, on_accent, accent_text, accent_tint,
                                          focus, warning, warning_tint, warning_text>;
  std::fwrite(sheet.data(), 1, sheet.size(), stdout);
}
