// Puts a company's own colors in a theme, and shows which of the others follow them.
#include <cstdio>
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr auto plain = theme::from(0x6d28d9);
constexpr theme::checked<plain> before;

// guide: look
constexpr auto look = theme::from(0x6d28d9)
                          .partner(0xffb300)                    // the second color of the logo
                          .with(danger, 0xb00020)               // the red of our warning labels
                          .with(theme::light, ground, 0xffffff) // a white page
                          .with(theme::dark, ground, 0x000000); // black, for an OLED screen
constexpr theme::checked<look> colors;
// guide: end

void show(const char* role, theme::hex was, theme::hex is) {
  if (was == is)
    std::printf("  %-12s %s\n", role, is.css().c_str());
  else
    std::printf("  %-12s %s -> %s\n", role, was.css().c_str(), is.css().c_str());
}

int main() {
  for (const theme::mode now : {theme::light, theme::dark}) {
    std::puts(now == theme::light ? "light" : "dark");
    show("ground", before[ground][now], colors[ground][now]);
    show("surface", before[surface][now], colors[surface][now]);
    show("border", before[border][now], colors[border][now]);
    show("accent", before[accent][now], colors[accent][now]);
    show("second", before[second][now], colors[second][now]);
    show("danger", before[danger][now], colors[danger][now]);
    show("danger-hover", before[danger_hover][now], colors[danger_hover][now]);
    show("danger-text", before[danger_text][now], colors[danger_text][now]);
    show("success", before[success][now], colors[success][now]);
  }
}
