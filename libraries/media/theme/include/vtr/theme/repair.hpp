// A way out of a finding, for an editor with a "fix" button:
//
//   if (const auto better = theme::repair(look, theme::dark, text_soft)) {
//     ask("use " + better->value.css() + "?");          // how far it moved: better->moved
//     look = look.instead(theme::dark, text_soft, better->value);
//   }
//
// The suggestion inside a finding settles that one pair. This looks at the whole theme: the
// color it gives removes a finding and brings no other.
#pragma once

#include <optional>

#include <vtr/theme/check.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme {

// A color that makes a theme better.
struct repaired {
  hex value{};
  double moved = 0; // from the color the role has now, in Oklab: 0.02 is just visible
};

namespace detail {
constexpr bool same(const finding& one, const finding& other) noexcept {
  return one.what == other.what && one.first == other.first && one.second == other.second;
}

// Fewer findings, and none that was not there before.
constexpr bool improves(const report& now, const report& before) noexcept {
  if (now.count + now.more >= before.count + before.more || now.more > 0)
    return false;
  for (const finding& each : now) {
    bool known = false;
    for (const finding& old : before)
      known = known || same(each, old);
    if (!known)
      return false;
  }
  return true;
}
} // namespace detail

// The shade of a role nearest to the one it has in this mode with which the theme has fewer
// findings and no new one; nothing when no shade of its hue does that, when the theme has no
// finding, or when it has no such role. It tries up to 100 shades and derives and checks the
// theme for each: a few hundredths of a second, for a click and not for a drag.
[[nodiscard]] constexpr std::optional<repaired> repair(const recipe& look, mode shown,
                                                       const role& who) noexcept {
  const palette colors = derive(look, shown);
  const report before = check(look, colors);
  const auto now = colors.find(who);
  if (!now || before.ok())
    return std::nullopt;
  const tone from = tone_of(*now);
  constexpr double step = 0.01;
  constexpr int steps = 100;
  for (int i = 1; i <= steps; ++i)
    for (const double way : {-step, step}) {
      const double lightness = from[0] + way * i;
      if (lightness < 0 || lightness > 1)
        continue;
      const hex value = fitted(shaded(from, lightness));
      const recipe trial = look.instead(shown, who, value);
      if (detail::improves(check(trial, derive(trial, shown)), before))
        return repaired{value, difference(*now, value)};
    }
  return std::nullopt;
}

} // namespace vtr::theme
