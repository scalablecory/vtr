// Whether a theme holds together, as values. The compile-time side (checked.hpp) prints the
// same findings as an error; an editor shows them while a person drags a color.
//
//   const theme::palette now = theme::derive(look, theme::dark);
//   for (const theme::finding& each : theme::check(look, now))
//     show(theme::describe(each).view());
//   // text-soft #8a8f98 on raised #ffffff: contrast 3.24, needs 4.5; #6f747c has it
//
// What is checked:
// - the library's requirements on its own roles (core_requirements in core_rules.hpp): text on the
//   three surfaces, on its button and on its own tint, outlines, the focus ring, the order of
//   surfaces that the program gave, that no fill is lost on a surface, and that success, warning,
//   danger and info can be told apart with normal, protan, deutan and tritan vision (simulated);
// - what the recipe's rules promise of the colors their roles ended up with (rule.hpp); how far
//   the colors of a set are from each other only where the program gave a color or a distance,
//   for a theme never fails for what the library chose;
// - the recipe's own requirements;
// - that every given color is one Rec. 2020 has, so that some screen can show it;
// - that the recipe makes sense: names that exist, no role given twice, nothing too long;
// - that the seeds still give what they gave when the recipe was saved, if it says so.
//
// `remarks` is for what is no fault: a red brand is close to the red of `danger`, and no
// color solves that.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include <vtr/theme/derive.hpp>
#include <vtr/theme/detail/examination.hpp>
#include <vtr/theme/finding.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme {

namespace detail {
template <class Color>
constexpr void compare_fingerprint(basic_report<Color>& out, const recipe& from,
                                   std::uint32_t now) noexcept {
  if (now != from.expected)
    out.add({.what = finding_kinds::kind::changed, .first = roles::brand, .fingerprint = now});
}

// Out of line, so that a check without a fingerprint does not reserve the stack for one.
template <class Color>
[[gnu::noinline]] constexpr void check_fingerprint(basic_report<Color>& out,
                                                   const recipe& from) noexcept {
  compare_fingerprint(out, from, fingerprint(from));
}

// Whether two fills would be taken for one another (`close`), or one of them for `danger` by
// somebody who is color blind, to whom a dark green brand is that red. The third color of a theme
// is compared with each of the others so.
template <class Color>
constexpr void remark_close(basic_report<Color>& out, role one, const Color& first, role other,
                            const Color& second) noexcept {
  using finding = basic_finding<Color>;
  if (close(first, second)) {
    out.add({.what = finding::kind::close,
             .first = one,
             .second = other,
             .first_color = first,
             .second_color = second});
    return;
  }
  if (other != roles::danger && one != roles::third)
    return;
  const sights here(first), there(second);
  finding worst{.what = finding::kind::alike,
                .first = one,
                .second = other,
                .first_color = first,
                .second_color = second,
                .got = told_apart,
                .needed = told_apart};
  for (int i = 1; i < sights::kinds; ++i)
    if (const double now = color::delta_e_ok(here.by[i], there.by[i]); now < worst.got)
      worst.got = now, worst.who = sights::each[i];
  if (worst.got < told_apart)
    out.add(worst);
}

// Whether, and why, a fill is not the color that was given for it.
template <class Color>
constexpr void remark_moved(basic_report<Color>& out, const recipe& from,
                            const basic_palette<Color>& colors, role fill, role given) noexcept {
  const auto now = colors.find(fill), wanted = colors.find(given);
  if (!now || !wanted || *now == *wanted || from.exempts(fill, given) ||
      from.replacement_of(fill, colors.shown) != nullptr)
    return;
  const bool text = carries_text(*wanted, for_text.at(colors.wanted));
  out.add({.what = text ? finding::kind::faint : finding::kind::wordless,
           .first = fill,
           .second = given,
           .first_color = *now,
           .second_color = *wanted});
}

// The surface on which a fill has the least contrast, when that is less than WCAG asks of a
// mark that must be seen to use the page (1.4.11). Only of a color that the program chose, as
// a seed or an override, or that a seed became: a yellow that the library picks, for `warning`
// or as the partner of a blue, has no such contrast on white in any theme.
template <class Color>
constexpr void remark_blends(basic_report<Color>& out, const recipe& from,
                             const basic_palette<Color>& colors, role fill) noexcept {
  using finding = basic_finding<Color>;
  const auto given = colors.find(fill);
  const bool chosen = fill == roles::accent || (fill == roles::second && from.has_second) ||
                      (fill == roles::third && from.third_from == third_color::given) ||
                      from.replacement_of(fill, colors.shown) != nullptr;
  if (!given || !chosen)
    return;
  finding worst{.what = finding::kind::blends, .first = fill, .first_color = *given};
  worst.needed = worst.got = for_marks.standard;
  for (const role& behind : surfaces)
    if (const Color under = colors.find(behind).value_or(*given); !from.exempts(fill, behind))
      if (const double now = contrast(*given, under); now < worst.got) {
        worst.second = behind;
        worst.second_color = under;
        worst.got = now;
      }
  if (worst.got < worst.needed)
    out.add(worst);
}

// The two most alike to some vision, of a set and what it keeps clear of, when they are nearer
// than would be good and that is no finding.
template <class Color>
constexpr void remark_alike(basic_report<Color>& out, const recipe& from,
                            const basic_palette<Color>& colors, const addition& each) noexcept {
  using finding = basic_finding<Color>;
  if (each.how.how != rule::kind::categories)
    return;
  const auto set = colors.all(each.who);
  const category_options& options = each.how.options;
  finding worst{.what = finding::kind::alike};
  double least = 1; // of what is wanted
  const auto given = [&](const role& who) {
    return from.replacement_of(who, colors.shown) != nullptr;
  };
  // When the pair is `checked`, the check asks for `asked` of the first `kinds` visions.
  const auto look = [&](const role& first, const Color& a, const role& second, const Color& b,
                        double wanted, double asked, int kinds, bool checked) {
    const sights here(a), there(b);
    for (int who = 0; who < sights::kinds; ++who)
      if (const double now = color::delta_e_ok(here.by[who], there.by[who]);
          now < least * wanted && (!checked || who >= kinds || now >= asked) &&
          !from.exempts(first, second)) {
        least = now / wanted;
        worst.first = first;
        worst.second = second;
        worst.first_color = a;
        worst.second_color = b;
        worst.got = now;
        worst.needed = wanted;
        worst.who = sights::each[who];
      }
  };
  for (std::size_t i = 0; i < set.size(); ++i) {
    const role member = each.set ? each.who[static_cast<int>(i)] : role{each.who.name};
    if (!from.exempts(each.who, each.who))
      for (std::size_t k = 0; k < i; ++k)
        look(each.who[static_cast<int>(k)], set[k], member, set[i], options.wanted_between(),
             options.least_between(each.who.count),
             options.for_everyone(each.who.count) ? sights::kinds : 1,
             options.least_apart >= 0 || given(member) || given(each.who[static_cast<int>(k)]));
    for (const role& avoided : each.how.avoid) {
      if (from.exempts(each.who, avoided))
        continue;
      const auto named = colors.meant(avoided, role::single, 0);
      for (int other = named.first; other < named.first + named.count; ++other)
        look(member, set[i], colors.who[other], colors.value[other], kept_clear, kept_clear,
             clear_kinds(options, each.who.count, avoided_by(each.how, colors)), given(member));
    }
  }
  if (least < 1)
    out.add(worst);
}

// For each status that a set was not told to keep clear of, the member nearest to it, when a
// person could take it for that status.
template <class Color>
constexpr void remark_meaning(basic_report<Color>& out, const recipe& from,
                              const basic_palette<Color>& colors, const addition& each) noexcept {
  using finding = basic_finding<Color>;
  if (each.how.how != rule::kind::categories)
    return;
  constexpr double alike = 0.07; // in Oklab, to normal vision: a neighbouring hue
  const auto set = colors.all(each.who);
  for (const role& status : {roles::success, roles::warning, roles::danger, roles::info}) {
    const auto fill = colors.find(status);
    bool told = !fill;
    for (const role& avoided : each.how.avoid)
      told = told || avoided == status;
    if (told)
      continue;
    finding nearest{.what = finding::kind::meaning, .second = status, .second_color = *fill};
    nearest.needed = nearest.got = alike;
    for (std::size_t i = 0; i < set.size(); ++i) {
      const role who = each.set ? each.who[static_cast<int>(i)] : role{each.who.name};
      if (const double now = difference(set[i], *fill);
          now < nearest.got && !from.exempts(who, status) && !from.exempts(each.who, status)) {
        nearest.first = who;
        nearest.first_color = set[i];
        nearest.got = now;
      }
    }
    if (nearest.got < alike)
      out.add(nearest);
  }
}

// Whether the recipe leaves open what a role of its own is for: nothing says what the role is
// readable on, nor what is readable on it. Marks that lie on it, such as the bars of a chart,
// say no more than that something does.
template <class Color>
constexpr void remark_unsettled(basic_report<Color>& out, const recipe& from,
                                const addition& asked) noexcept {
  using kind = rule::kind;
  const rule& own = asked.how;
  if (own.settled || own.how == kind::ink || own.how == kind::step)
    return;
  for (const need& each : own.needs)
    if (each.what != need::kind::apart)
      return;
  const std::string_view name = asked.who.name;
  bool under = false; // something lies on it
  for (const requirement& each : from.requirements) {
    const bool contrast = each.what == requirement::kind::contrast;
    if ((contrast || each.what == requirement::kind::seen) && each.first.name == name)
      return;
    for (const role& other : each.others)
      if (other.name == name) {
        if (contrast)
          return;
        under = under || each.what == requirement::kind::seen;
      }
  }
  for (const addition& each : from.additions) {
    if ((each.how.how == kind::ink && each.how.from.name == name) ||
        (each.how.how == kind::step && each.how.to.name == name))
      return;
    for (const need& each_need : each.how.needs) {
      if (each_need.other.name != name || each_need.what == need::kind::apart)
        continue;
      // Text on it: one color, since a set of that contrast is as often one of marks.
      if (each_need.what == need::kind::carried ||
          (!each.set && each_need.what == need::kind::readable &&
           each_need.least[0] >= for_text.standard))
        return;
      under = true;
    }
  }
  out.add({.what = under ? finding::kind::bare : finding::kind::unchecked, .first = role{name}});
}

// Whether a button that is pressed, or has the pointer on it, looks as it did.
template <class Color>
constexpr void remark_still(basic_report<Color>& out, const recipe& from,
                            const basic_palette<Color>& colors, const role& stepped,
                            const role& fill) noexcept {
  constexpr double noticed = 0.012; // in Oklab
  const auto now = colors.find(stepped), before = colors.find(fill);
  if (now && before && !from.exempts(stepped, fill) && difference(*now, *before) < noticed)
    out.add({.what = finding::kind::still,
             .first = stepped,
             .second = fill,
             .first_color = *now,
             .second_color = *before});
}
template <class Color>
constexpr void remark_steps(basic_report<Color>& out, const recipe& from,
                            const basic_palette<Color>& colors) noexcept {
  for (const core_rule& each : core_rules)
    if (each.how.how == rule::kind::step)
      remark_still(out, from, colors, each.who, each.how.from);
  if (from.has_third())
    for (const core_rule& each : third_rules)
      if (each.how.how == rule::kind::step)
        remark_still(out, from, colors, each.who, each.how.from);
  for (const addition& each : from.additions)
    if (each.how.how == rule::kind::step)
      for (int i = 0; i < each.who.count; ++i) {
        const int fill = colors.index_for(each.how.from, i);
        if (fill >= 0)
          remark_still(out, from, colors, each.set ? each.who[i] : role{each.who.name},
                       colors.who[fill]);
      }
}
} // namespace detail

// Everything wrong with a theme; nothing when it is fine. `colors` is what derive gave for
// `from`. The README has the stack it takes.
template <class Color>
[[nodiscard]] constexpr basic_report<Color> check(const recipe& from,
                                                  const basic_palette<Color>& colors) noexcept {
  detail::examination<Color> work(from, colors);
  const int parts = work.parts(from);
  for (int part = 0; part + 1 < parts; ++part)
    (void)work.run(part);
  basic_report<Color> out = work.run(parts - 1);
  // One fingerprint covers all kinds of screen, and is said once.
  if constexpr (!detail::is_wide_color<Color>)
    if (from.expected != 0)
      detail::check_fingerprint(out, from);
  return out;
}

// What someone who chose these colors would want to know, though nothing is wrong:
// - `accent` moved away from the brand color, or `second` or `third` from the color given for it;
// - a fill that the program chose, as a seed or an override, has less contrast on a surface than
//   a mark needs, so that its button wants an outline;
// - two of `accent`, `second` and `danger` are nearly one color, or one of the first two is
//   `danger` to somebody who is color blind;
// - `third` is nearly the color of one of those three, or is it to somebody who is color blind;
// - two of a set, or one of it and a color it keeps clear of, look alike to some vision. What
//   the library chose is only this, and a finding where two of a set are one color;
// - a member of a set is close to a status color that the set was not told to keep clear of;
// - nothing says what a role of the recipe is for, or which text lies on it;
// - a button looks the same under the pointer, or pressed, as before.
// An exempted pair, or a set exempted with itself, is left out.
template <class Color>
[[nodiscard]] constexpr basic_report<Color> remarks(const recipe& from,
                                                    const basic_palette<Color>& colors) noexcept {
  basic_report<Color> out;
  detail::remark_moved(out, from, colors, roles::accent, roles::brand);
  if (from.has_second)
    detail::remark_moved(out, from, colors, roles::second, roles::partner);
  for (const role& fill :
       {roles::accent, roles::second, roles::success, roles::warning, roles::danger, roles::info})
    detail::remark_blends(out, from, colors, fill);
  const auto compare = [&](const role& one, const role& other) {
    const auto first = colors.find(one), second = colors.find(other);
    if (first && second && !from.exempts(one, other))
      detail::remark_close(out, one, *first, other, *second);
  };
  compare(roles::accent, roles::danger);
  compare(roles::second, roles::danger);
  compare(roles::second, roles::accent);
  if (from.has_third()) {
    if (from.third_from == third_color::given)
      detail::remark_moved(out, from, colors, roles::third, roles::other_partner);
    detail::remark_blends(out, from, colors, roles::third);
    for (const role& other : {roles::danger, roles::accent, roles::second})
      compare(roles::third, other);
  }
  for (const addition& each : from.additions) {
    detail::remark_alike(out, from, colors, each);
    detail::remark_meaning(out, from, colors, each);
    detail::remark_unsettled(out, from, each);
  }
  detail::remark_steps(out, from, colors);
  return out;
}

} // namespace vtr::theme
