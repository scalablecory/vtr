// The only file of the program that includes the theme library.
#include "app_colors.hpp"
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr theme::role_set lane{"lane", 4};
constexpr auto look = theme::from(0x6d28d9).add(
    lane, theme::categories().clear_of(danger).readable_on(ground, theme::for_marks));
constexpr theme::checked<look> colors;

consteval app_colors pick(theme::mode now) {
  app_colors out{.ground = colors[ground][now].code,
                 .text = colors[text][now].code,
                 .accent = colors[accent][now].code,
                 .on_accent = colors[on_accent][now].code,
                 .failed = colors[danger][now].code,
                 .on_failed = colors[on_danger][now].code,
                 .lane = {}};
  for (int i = 0; i < lane.count; ++i)
    out.lane[i] = colors[lane[i]][now].code;
  return out;
}

constexpr app_colors day_colors = pick(theme::light), night_colors = pick(theme::dark);
