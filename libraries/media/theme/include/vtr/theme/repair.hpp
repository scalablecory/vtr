// A way out of a finding, for an editor with a "fix" button:
//
//   if (const auto better = theme::repair(look, theme::dark, text_soft)) {
//     offer(better->value.css(), better->moved);        // the color, and how far it moved
//     look = look.instead(theme::dark, text_soft, better->value);
//   }
//
// The suggestion inside a finding settles that one pair. This looks at the whole theme: the
// color it gives removes as many findings as a shade can, and brings no other. With a finding
// or a remark as the last argument it is the way out of that one alone.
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
// Of remarks, which name the worst pair alone: another partner is the same remark.
constexpr bool same_remark(const finding& one, const finding& other) noexcept {
  return one.what == other.what && one.first == other.first;
}

// Whether every finding was there before.
constexpr bool nothing_new(const report& now, const report& before,
                           bool (*alike)(const finding&, const finding&) noexcept = same) noexcept {
  if (now.more > 0)
    return false;
  for (const finding& each : now) {
    bool known = false;
    for (const finding& old : before)
      known = known || alike(each, old);
    if (!known)
      return false;
  }
  return true;
}

// Calls `take` with the shades of a color, the nearest first, until it returns true.
template <class Take>
constexpr void each_shade(hex of, Take take) noexcept {
  const tone from = tone_of(of);
  constexpr double step = 0.01;
  constexpr int steps = 100;
  for (int i = 1; i <= steps; ++i)
    for (const double way : {-step, step})
      if (const double lightness = from[0] + way * i; lightness >= 0 && lightness <= 1)
        if (take(fitted(shaded(from, lightness))))
          return;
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
  std::optional<repaired> best;
  int fewest = before.count + before.more;
  detail::each_shade(*now, [&](hex value) {
    const recipe trial = look.instead(shown, who, value);
    const report after = check(trial, derive(trial, shown));
    if (after.count < fewest && detail::nothing_new(after, before)) {
      best = repaired{value, difference(*now, value)};
      fewest = after.count;
    }
    return fewest == 0;
  });
  return best;
}

// The nearest shade of a role with which `about`, a finding or a remark of this theme, is gone,
// and which brings neither a finding nor a remark that was not there; nothing when no shade of
// its hue does that. The other findings may stay. It takes as long as the one above.
[[nodiscard]] constexpr std::optional<repaired>
repair(const recipe& look, mode shown, const role& who, const finding& about) noexcept {
  const palette colors = derive(look, shown);
  const report faults = check(look, colors), notes = remarks(look, colors);
  const auto now = colors.find(who);
  if (!now)
    return std::nullopt;
  std::optional<repaired> best;
  detail::each_shade(*now, [&](hex value) {
    const recipe trial = look.instead(shown, who, value);
    const palette then = derive(trial, shown);
    const report left = check(trial, then);
    for (const finding& each : left)
      if (detail::same(each, about))
        return false;
    if (!detail::nothing_new(left, faults))
      return false;
    const report said = remarks(trial, then);
    for (const finding& each : said)
      if (detail::same_remark(each, about))
        return false;
    if (!detail::nothing_new(said, notes, detail::same_remark))
      return false;
    best = repaired{value, difference(*now, value)};
    return true;
  });
  return best;
}

} // namespace vtr::theme
