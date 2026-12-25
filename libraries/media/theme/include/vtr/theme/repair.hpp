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
//
// Of a recipe with colors beyond sRGB it looks at the theme for each kind of screen, all of
// which one color must serve.
#pragma once

#include <optional>

#include <vtr/theme/check.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme {

// A color that makes a theme better: a hex, or of a recipe with wider colors a finer one.
struct repaired {
  given_color value{};
  double moved = 0; // from the color the role has now, in Oklab: 0.02 is just visible
};

namespace detail {
template <class One, class Other>
constexpr bool same(const One& one, const Other& other) noexcept {
  return one.what == other.what && one.first == other.first && one.second == other.second;
}
// Of remarks, which name the worst pair alone: another partner is the same remark.
template <class One, class Other>
constexpr bool same_remark(const One& one, const Other& other) noexcept {
  return one.what == other.what && one.first == other.first;
}
// Whether every finding was there before.
template <class Color>
constexpr bool nothing_new(const basic_report<Color>& now, const basic_report<Color>& before,
                           bool remarks) noexcept {
  if (now.more > 0)
    return false;
  for (const auto& each : now) {
    bool known = false;
    for (const auto& old : before)
      known = known || (remarks ? same_remark(each, old) : same(each, old));
    if (!known)
      return false;
  }
  return true;
}
template <class Color, class About>
constexpr bool names(const basic_report<Color>& of, const About& about, bool remarks) noexcept {
  for (const auto& each : of)
    if (remarks ? same_remark(each, about) : same(each, about))
      return true;
  return false;
}

// One mode of a theme for the screens that its recipe has colors for, and what is said of it.
struct plain_theme {
  using reports = report;
  palette colors{};

  constexpr plain_theme(const recipe& look, mode shown) noexcept : colors(derive(look, shown)) {}
  constexpr reports found(const recipe& look, bool remarks) const noexcept {
    return remarks ? theme::remarks(look, colors) : check(look, colors);
  }
  static constexpr int count(const reports& of) noexcept { return of.count; }
  static constexpr int more(const reports& of) noexcept { return of.more; }
  static constexpr bool adds_nothing(const reports& now, const reports& before,
                                     bool remarks) noexcept {
    return nothing_new(now, before, remarks);
  }
  template <class About>
  static constexpr bool names(const reports& of, const About& about, bool remarks) noexcept {
    return detail::names(of, about, remarks);
  }
  // Calls `take` with the color of a role, in the widest type there is.
  template <class Take>
  constexpr void with_color(const role& who, Take take) const noexcept {
    if (const auto now = colors.find(who))
      take(*now);
  }
};
struct wide_theme {
  struct reports {
    report srgb{};
    basic_report<p3_shade> p3{};
    basic_report<rec2020_shade> rec2020{};
  };
  wide_palette colors{};

  constexpr wide_theme(const recipe& look, mode shown) noexcept
      : colors(derive_wide(look, shown)) {}
  constexpr reports found(const recipe& look, bool remarks) const noexcept {
    const auto of = [&](const auto& each) {
      return remarks ? theme::remarks(look, each) : check(look, each);
    };
    reports out;
    out.srgb = of(colors.srgb);
    if (colors.widest >= gamut::p3)
      out.p3 = of(colors.p3);
    if (colors.widest >= gamut::rec2020)
      out.rec2020 = of(colors.rec2020);
    return out;
  }
  static constexpr int count(const reports& of) noexcept {
    return of.srgb.count + of.p3.count + of.rec2020.count;
  }
  static constexpr int more(const reports& of) noexcept {
    return of.srgb.more + of.p3.more + of.rec2020.more;
  }
  static constexpr bool adds_nothing(const reports& now, const reports& before,
                                     bool remarks) noexcept {
    return nothing_new(now.srgb, before.srgb, remarks) && nothing_new(now.p3, before.p3, remarks) &&
           nothing_new(now.rec2020, before.rec2020, remarks);
  }
  template <class About>
  static constexpr bool names(const reports& of, const About& about, bool remarks) noexcept {
    return detail::names(of.srgb, about, remarks) || detail::names(of.p3, about, remarks) ||
           detail::names(of.rec2020, about, remarks);
  }
  template <class Take>
  constexpr void with_color(const role& who, Take take) const noexcept {
    const int at = colors.srgb.index(who);
    if (at < 0)
      return;
    if (colors.widest >= gamut::rec2020)
      take(colors.rec2020.value[at]);
    else if (colors.widest >= gamut::p3)
      take(colors.p3.value[at]);
    else
      take(colors.srgb.value[at]);
  }
};

// Calls `take` with the shades of a color, the nearest first, until it returns true.
template <class Color, class Take>
constexpr void each_shade(const Color& of, Take take) noexcept {
  const tone from = tone_of(of);
  constexpr double step = 0.01;
  constexpr int steps = 100;
  for (int i = 1; i <= steps; ++i)
    for (const double way : {-step, step})
      if (const double lightness = from[0] + way * i; lightness >= 0 && lightness <= 1)
        if (take(Color::fitted(shaded(from, lightness))))
          return;
}

template <class Theme>
constexpr std::optional<repaired> repair_most(const recipe& look, mode shown,
                                              const role& who) noexcept {
  const Theme all(look, shown);
  const typename Theme::reports before = all.found(look, false);
  std::optional<repaired> best;
  int fewest = Theme::count(before) + Theme::more(before);
  if (Theme::count(before) == 0)
    return best;
  all.with_color(who, [&](const auto& now) {
    each_shade(now, [&](const auto& value) {
      const recipe trial = look.instead(shown, who, value);
      const typename Theme::reports after = Theme(trial, shown).found(trial, false);
      if (Theme::count(after) < fewest && Theme::adds_nothing(after, before, false)) {
        best = repaired{value, difference(now, value)};
        fewest = Theme::count(after);
      }
      return fewest == 0;
    });
  });
  return best;
}

template <class Theme, class Finding>
constexpr std::optional<repaired> repair_one(const recipe& look, mode shown, const role& who,
                                             const Finding& about) noexcept {
  const Theme all(look, shown);
  const typename Theme::reports faults = all.found(look, false), notes = all.found(look, true);
  std::optional<repaired> best;
  all.with_color(who, [&](const auto& now) {
    each_shade(now, [&](const auto& value) {
      const recipe trial = look.instead(shown, who, value);
      const Theme then(trial, shown);
      const typename Theme::reports left = then.found(trial, false);
      if (Theme::names(left, about, false) || !Theme::adds_nothing(left, faults, false))
        return false;
      const typename Theme::reports said = then.found(trial, true);
      if (Theme::names(said, about, true) || !Theme::adds_nothing(said, notes, true))
        return false;
      best = repaired{value, difference(now, value)};
      return true;
    });
  });
  return best;
}
// Out of line, for the stack of a program whose recipes are all of sRGB.
[[gnu::noinline]] constexpr std::optional<repaired> repair_most_wide(const recipe& look, mode shown,
                                                                     const role& who) noexcept {
  return repair_most<wide_theme>(look, shown, who);
}
template <class Finding>
[[gnu::noinline]] constexpr std::optional<repaired>
repair_one_wide(const recipe& look, mode shown, const role& who, const Finding& about) noexcept {
  return repair_one<wide_theme>(look, shown, who, about);
}
} // namespace detail

// The shade of a role that leaves the theme the fewest findings in this mode and brings no new
// one, and of those the nearest to the one it has; nothing when no shade of its hue removes a
// finding, when the theme has none, or when it has no such role. It tries up to 100 shades and
// derives and checks the theme for each: a few hundredths of a second, for a click and not
// for a drag.
[[nodiscard]] constexpr std::optional<repaired> repair(const recipe& look, mode shown,
                                                       const role& who) noexcept {
  return look.widest() == gamut::srgb ? detail::repair_most<detail::plain_theme>(look, shown, who)
                                      : detail::repair_most_wide(look, shown, who);
}

// The nearest shade of a role with which `about`, a finding or a remark of this theme, is gone,
// and which brings neither a finding nor a remark that was not there; nothing when no shade of
// its hue does that. The other findings may stay. It takes as long as the one above.
template <class Color>
[[nodiscard]] constexpr std::optional<repaired> repair(const recipe& look, mode shown,
                                                       const role& who,
                                                       const basic_finding<Color>& about) noexcept {
  return look.widest() == gamut::srgb
             ? detail::repair_one<detail::plain_theme>(look, shown, who, about)
             : detail::repair_one_wide(look, shown, who, about);
}

} // namespace vtr::theme
