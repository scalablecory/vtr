// A way out of a finding, for an editor with a "fix" button:
//
//   if (const auto better = theme::repair(look, theme::dark, text_soft)) {
//     offer(better->value.css(), better->moved);        // the color, and how far it moved
//     look = look.instead(theme::dark, text_soft, better->value);
//   }
//
// The suggestion inside a finding settles that one pair. This looks at the whole theme: the
// color it gives removes as many findings as a shade can, and brings no other.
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

// Whether every finding was there before.
constexpr bool nothing_new(const report& now, const report& before) noexcept {
  if (now.more > 0)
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

// The shade of a role that leaves the theme the fewest findings in this mode and brings no new
// one, and of those the nearest to the one it has; nothing when no shade of its hue removes a
// finding, when the theme has none, or when it has no such role. It tries up to 100 shades and
// derives and checks the theme for each: a few hundredths of a second, for a click and not
// for a drag.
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
  std::optional<repaired> best;
  int fewest = before.count + before.more;
  for (int i = 1; i <= steps; ++i)
    for (const double way : {-step, step}) {
      const double lightness = from[0] + way * i;
      if (lightness < 0 || lightness > 1)
        continue;
      const hex value = fitted(shaded(from, lightness));
      const recipe trial = look.instead(shown, who, value);
      const report after = check(trial, derive(trial, shown));
      if (after.count >= fewest || !detail::nothing_new(after, before))
        continue;
      best = repaired{value, difference(*now, value)};
      fewest = after.count;
      if (fewest == 0)
        return best;
    }
  return best;
}

} // namespace vtr::theme
