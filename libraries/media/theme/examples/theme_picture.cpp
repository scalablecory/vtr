// Draws the first program's theme as an SVG picture: the same small form in light and dark.
#include <cstdio>
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr auto look = theme::from(0x6d28d9);
constexpr theme::checked<look, theme::light> day;
constexpr theme::checked<look, theme::dark> night;

void box(int x, int y, int width, int height, int round, theme::hex fill, theme::hex edge) {
  std::printf("<rect x=\"%d.5\" y=\"%d.5\" width=\"%d\" height=\"%d\" rx=\"%d\" fill=\"%s\" "
              "stroke=\"%s\"/>\n",
              x, y, width, height, round, fill.css().c_str(), edge.css().c_str());
}
void say(int x, int y, const char* words, theme::hex color, const char* style = "") {
  std::printf("<text x=\"%d\" y=\"%d\" fill=\"%s\"%s>%s</text>\n", x, y, color.css().c_str(), style,
              words);
}

// One theme, with its left edge at x.
template <const auto& Theme>
void form(int x) {
  const char* const bold = " text-anchor=\"middle\" font-weight=\"600\"";
  std::printf("<rect x=\"%d\" width=\"300\" height=\"262\" fill=\"%s\"/>\n", x,
              Theme[ground].css().c_str());
  box(x + 16, 16, 267, 172, 10, Theme[surface], Theme[line]);
  say(x + 32, 44, "Invite someone", Theme[text], " font-size=\"17\" font-weight=\"600\"");
  say(x + 32, 65, "They can read, and not change.", Theme[text_soft]);
  box(x + 32, 80, 234, 32, 6, Theme[ground], Theme[outline]);
  say(x + 42, 101, "name@example.org", Theme[text_faint]);
  box(x + 32, 130, 78, 34, 7, Theme[accent], Theme[accent]);
  say(x + 71, 152, "Invite", Theme[on_accent], bold);
  box(x + 120, 130, 72, 34, 7, Theme[second], Theme[second]);
  say(x + 156, 152, "Share", Theme[on_second], bold);
  say(x + 208, 152, "Not now", Theme[accent_text]);

  const struct {
    const char* word;
    theme::hex fill, ink, tint, on_tint;
  } outcome[] = {
      {"sent", Theme[success], Theme[on_success], Theme[success_tint], Theme[success_text]},
      {"late", Theme[warning], Theme[on_warning], Theme[warning_tint], Theme[warning_text]},
      {"failed", Theme[danger], Theme[on_danger], Theme[danger_tint], Theme[danger_text]},
      {"note", Theme[info], Theme[on_info], Theme[info_tint], Theme[info_text]}};
  for (int i = 0; i < 4; ++i) {
    const auto& [word, fill, ink, tint, on_tint] = outcome[i];
    const int left = x + 16 + 68 * i;
    box(left, 200, 62, 20, 10, fill, fill);
    say(left + 31, 214, word, ink, " text-anchor=\"middle\" font-size=\"12\"");
    box(left, 226, 62, 20, 10, tint, tint);
    say(left + 31, 240, word, on_tint, " text-anchor=\"middle\" font-size=\"12\"");
  }
}

int main() {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 600 262\" width=\"600\" "
            "font-family=\"sans-serif\" font-size=\"13\">");
  form<day>(0);
  form<night>(300);
  std::puts("</svg>");
}
