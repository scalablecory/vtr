// Draws the first program's theme as an SVG picture: the same small form in light and dark.
#include <cstdio>
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr auto look = theme::from(0x6d28d9);
constexpr theme::checked<look> colors;

void box(int x, int y, int width, int height, int round, theme::hex fill, theme::hex edge) {
  std::printf("<rect x=\"%d.5\" y=\"%d.5\" width=\"%d\" height=\"%d\" rx=\"%d\" fill=\"%s\" "
              "stroke=\"%s\"/>\n",
              x, y, width, height, round, fill.css().c_str(), edge.css().c_str());
}
void say(int x, int y, const char* words, theme::hex color, const char* style = "") {
  std::printf("<text x=\"%d\" y=\"%d\" fill=\"%s\"%s>%s</text>\n", x, y, color.css().c_str(), style,
              words);
}

// The form in one mode, with its left edge at x.
void form(int x, theme::mode now) {
  const char* const bold = " text-anchor=\"middle\" font-weight=\"600\"";
  std::printf("<rect x=\"%d\" width=\"300\" height=\"262\" fill=\"%s\"/>\n", x,
              colors[ground][now].css().c_str());
  box(x + 16, 16, 267, 172, 10, colors[surface][now], colors[border][now]);
  say(x + 32, 44, "Invite someone", colors[text][now], " font-size=\"17\" font-weight=\"600\"");
  say(x + 32, 65, "They can read, and not change.", colors[text_soft][now]);
  box(x + 32, 80, 234, 32, 6, colors[ground][now], colors[outline][now]);
  say(x + 42, 101, "name@example.org", colors[text_faint][now]);
  box(x + 32, 130, 78, 34, 7, colors[accent][now], colors[accent][now]);
  say(x + 71, 152, "Invite", colors[on_accent][now], bold);
  box(x + 120, 130, 72, 34, 7, colors[second][now], colors[second][now]);
  say(x + 156, 152, "Share", colors[on_second][now], bold);
  say(x + 208, 152, "Not now", colors[accent_text][now]);

  const struct {
    const char* word;
    theme::by_mode<theme::hex> fill, ink, tint, on_tint;
  } outcome[] = {
      {"sent", colors[success], colors[on_success], colors[success_tint], colors[success_text]},
      {"late", colors[warning], colors[on_warning], colors[warning_tint], colors[warning_text]},
      {"failed", colors[danger], colors[on_danger], colors[danger_tint], colors[danger_text]},
      {"note", colors[info], colors[on_info], colors[info_tint], colors[info_text]}};
  for (int i = 0; i < 4; ++i) {
    const auto& [word, fill, ink, tint, on_tint] = outcome[i];
    const int left = x + 16 + 68 * i;
    box(left, 200, 62, 20, 10, fill[now], fill[now]);
    say(left + 31, 214, word, ink[now], " text-anchor=\"middle\" font-size=\"12\"");
    box(left, 226, 62, 20, 10, tint[now], tint[now]);
    say(left + 31, 240, word, on_tint[now], " text-anchor=\"middle\" font-size=\"12\"");
  }
}

int main() {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 600 262\" width=\"600\" "
            "font-family=\"sans-serif\" font-size=\"13\">");
  form(0, theme::light);
  form(300, theme::dark);
  std::puts("</svg>");
}
