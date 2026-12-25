// A theme from a green that sRGB does not have: its style sheet, and its colors for a program
// that draws on a screen with Display P3 itself.
#include <cstdio>
#include <vtr/color/gamut.hpp>
#include <vtr/theme/css.hpp>
#include <vtr/theme/wide.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

// guide: look
constexpr auto look = theme::from(theme::p3(0x00c26e));
constexpr theme::checked<look> colors;
// guide: end

// guide: sheet
constexpr auto sheet = theme::css_sheet<colors, ground, accent, on_accent>;
// guide: end

int main() {
  std::fwrite(sheet.data(), 1, sheet.size(), stdout);
  // guide: draw
  constexpr auto button = theme::on<vtr::color::display_p3, colors>[accent][theme::light];
  constexpr auto lit = vtr::color::clip(button.as<vtr::color::display_p3, float>());
  std::printf("a button is %s, or (%.3f %.3f %.3f) of P3\n",
              colors[accent][theme::light].css().c_str(), lit[0], lit[1], lit[2]);
  // guide: end
}
