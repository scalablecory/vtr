// Puts a company's own colors in a theme, and shows which of the others follow them.
#include <cstdio>
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr auto plain = theme::from(0x6d28d9);
constexpr theme::checked<plain, theme::dark> before;

// guide: look
constexpr auto look = theme::from(0x6d28d9)
                          .partner(0xffb300)                    // the second color of the logo
                          .with(danger, 0xb00020)               // the red of our warning labels
                          .with(theme::dark, ground, 0x000000); // black, for an OLED screen
constexpr theme::checked<look, theme::light> day;
constexpr theme::checked<look, theme::dark> night;
// guide: end

void show(const char* role, theme::hex was, theme::hex is) {
  if (was == is)
    std::printf("%-12s %s\n", role, is.css().c_str());
  else
    std::printf("%-12s %s -> %s\n", role, was.css().c_str(), is.css().c_str());
}

int main() {
  show("ground", before[ground], night[ground]);
  show("surface", before[surface], night[surface]);
  show("accent", before[accent], night[accent]);
  show("second", before[second], night[second]);
  show("on-second", before[on_second], night[on_second]);
  show("danger", before[danger], night[danger]);
  show("danger-hover", before[danger_hover], night[danger_hover]);
  show("danger-text", before[danger_text], night[danger_text]);
  show("success", before[success], night[success]);
}
