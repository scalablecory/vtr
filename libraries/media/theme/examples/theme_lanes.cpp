// Draws who had which meeting room, with a color for each room, as an SVG picture.
#include <cstdio>
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

// guide: roles
constexpr theme::role track{"track"};
constexpr theme::role_set room{"room", 6}, over{"over", 6};

constexpr auto look =
    theme::from(0x0f766e)
        .add(track, theme::mix(surface, text, 0.08))         // from the surface towards the text
        .add(room, theme::categories()                       // six of equal weight
                       .clear_of({danger, warning, success}) // none that seems to mean something
                       .readable_on(track, theme::for_marks))
        .add(over, theme::mix(room, track, 0.55).decorative()); // each room's color, faded
constexpr theme::checked<look, theme::dark> night;
// guide: end

struct meeting {
  int in, from, to; // the room, and hours
};
constexpr meeting meetings[] = {{0, 8, 10},  {0, 13, 15}, {1, 9, 12},  {2, 8, 9},  {2, 11, 14},
                                {3, 10, 13}, {4, 8, 11},  {4, 14, 16}, {5, 9, 10}, {5, 12, 16}};

// A bar in the row of a room, from one hour to another.
void bar(int row, int from, int to, theme::hex fill) {
  std::printf("<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"18\" rx=\"3\" fill=\"%s\"/>\n",
              90 + 58 * (from - 8), 16 + 28 * row, 58 * (to - from) - 2, fill.css().c_str());
}

int main() {
  std::printf("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 568 194\" width=\"568\" "
              "font-family=\"sans-serif\" font-size=\"13\">\n"
              "<rect width=\"568\" height=\"194\" rx=\"8\" fill=\"%s\"/>\n",
              night[surface].css().c_str());
  for (int i = 0; i < room.count; ++i) {
    std::printf("<text x=\"18\" y=\"%d\" fill=\"%s\">Room %d</text>\n", 30 + 28 * i,
                night[text_soft].css().c_str(), i + 1);
    bar(i, 8, 16, night[track]);
  }

  // guide: draw
  constexpr auto rooms = night.all<room>(), faded = night.all<over>();
  constexpr int now = 12;
  for (const auto& [in, from, to] : meetings)
    bar(in, from, to, to <= now ? faded[in] : rooms[in]);
  // guide: end
  std::puts("</svg>");
}
