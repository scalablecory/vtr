// The only file of the program that includes the theme library.
#include "app_colors.hpp"
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr theme::role_set lane{"lane", 4};
constexpr auto look = theme::from(0x6d28d9).add(lane, theme::categories().readable_on(surface));
constexpr theme::checked<look, theme::light> day;
constexpr theme::checked<look, theme::dark> night;

template <const auto& Theme>
consteval app_colors pick() {
  app_colors out{.ground = Theme[ground].code,
                 .text = Theme[text].code,
                 .accent = Theme[accent].code,
                 .on_accent = Theme[on_accent].code,
                 .failed = Theme[danger].code,
                 .lane = {}};
  for (int i = 0; i < lane.count; ++i)
    out.lane[i] = Theme[lane[i]].code;
  return out;
}

constexpr app_colors day_colors = pick<day>(), night_colors = pick<night>();
