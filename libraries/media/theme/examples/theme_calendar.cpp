// Draws one day of a calendar as an SVG picture, light and dark. Three people share it, and each
// has one of the three colors of a triad: a filled block for what is fixed, a tinted one for what
// is only an idea.
#include <cstdio>
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

// guide: look
constexpr auto look =
    theme::from(0x6d28d9).partner(theme::harmony::triad).third(); // the triad's other color
constexpr theme::checked<look> colors;
// guide: end

struct person {
  const char* name;
  theme::by_mode<theme::hex> fill, ink, tint, on_tint;
};
constexpr person people[] = {
    {"Ada", colors[accent], colors[on_accent], colors[accent_tint], colors[accent_text]},
    {"Ben", colors[second], colors[on_second], colors[second_tint], colors[second_text]},
    {"Cleo", colors[third], colors[on_third], colors[third_tint], colors[third_text]}};

struct event {
  int who;    // of `people`
  int from;   // in quarters of an hour after 9
  int length; // in the same
  bool fixed;
  const char* what;
};
constexpr event events[] = {{0, 0, 4, true, "Dentist"},       {0, 6, 5, false, "Climbing?"},
                            {1, 2, 6, true, "Board meeting"}, {1, 10, 3, false, "Call Mum"},
                            {2, 1, 3, false, "Library"},      {2, 5, 7, true, "Exam"}};

void draw(int x, theme::mode now) {
  std::printf("<rect x=\"%d\" width=\"300\" height=\"232\" fill=\"%s\"/>\n", x,
              colors[surface][now].css().c_str());
  for (int hour = 0; hour < 4; ++hour) {
    const int y = 40 + 48 * hour;
    std::printf("<path d=\"M%d %d.5h256\" stroke=\"%s\"/>\n", x + 36, y,
                colors[border][now].css().c_str());
    std::printf("<text x=\"%d\" y=\"%d\" text-anchor=\"end\" fill=\"%s\">%d</text>\n", x + 28,
                y + 4, colors[text_soft][now].css().c_str(), 9 + hour);
  }
  for (int i = 0; i < 3; ++i)
    std::printf("<text x=\"%d\" y=\"24\" font-weight=\"600\" fill=\"%s\">%s</text>\n",
                x + 44 + 84 * i, people[i].on_tint[now].css().c_str(), people[i].name);
  for (const event& each : events) {
    const person& who = people[each.who];
    const int left = x + 40 + 84 * each.who, top = 41 + 12 * each.from;
    std::printf("<rect x=\"%d\" y=\"%d\" width=\"78\" height=\"%d\" rx=\"6\" fill=\"%s\"/>\n", left,
                top, 12 * each.length - 2, (each.fixed ? who.fill : who.tint)[now].css().c_str());
    std::printf("<text x=\"%d\" y=\"%d\" font-size=\"11\" fill=\"%s\">%s</text>\n", left + 6,
                top + 17, (each.fixed ? who.ink : who.on_tint)[now].css().c_str(), each.what);
  }
}

int main() {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 600 232\" width=\"600\" "
            "font-family=\"sans-serif\" font-size=\"13\">");
  draw(0, theme::light);
  draw(300, theme::dark);
  std::puts("</svg>");
}
