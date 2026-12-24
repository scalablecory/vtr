// Whether a theme holds together, as values. The compile-time side (checked.hpp) prints the
// same findings as an error; an editor shows them while a person drags a color.
//
//   const theme::palette now = theme::derive(look, theme::dark);
//   for (const theme::finding& each : theme::check(look, now))
//     show(theme::describe(each).view());
//   // text-soft #8a8f98 on raised #ffffff: contrast 3.24, needs 4.5; #6f747c has it
//
// What is checked:
// - the library's requirements on its own roles (core_requirements in core_rules.hpp): text
//   on the three surfaces, on its button and on its own tint, outlines, the focus ring, the
//   surfaces in order, that no fill is lost on a surface, and that success, warning, danger
//   and info can be told apart with normal, protan, deutan and tritan vision (simulated);
// - what the recipe's rules promise of the colors their roles ended up with (rule.hpp);
// - the recipe's own requirements;
// - that every given color is one sRGB has;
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
constexpr void compare_fingerprint(report& out, const recipe& from, std::uint32_t now) noexcept {
  if (now != from.expected)
    out.add({.what = finding::kind::changed, .first = roles::brand, .fingerprint = now});
}

// Out of line, so that a check without a fingerprint does not reserve the stack for one.
[[gnu::noinline]] constexpr void check_fingerprint(report& out, const recipe& from) noexcept {
  compare_fingerprint(out, from, fingerprint(from));
}

// Whether two fills would be taken for one another: Oklab with half the lightness, which a
// shadow or a pressed button changes too.
constexpr bool close(hex first, hex second) noexcept {
  constexpr double near = 0.1;
  auto here = first.as<color::oklab>(), there = second.as<color::oklab>();
  here.c[0] /= 2;
  there.c[0] /= 2;
  return color::delta_e_ok(here, there) < near;
}

// Whether, and why, a fill is not the color that was given for it.
constexpr void remark_moved(report& out, const recipe& from, const palette& colors, role fill,
                            role given) noexcept {
  const auto now = colors.find(fill), wanted = colors.find(given);
  if (!now || !wanted || *now == *wanted || from.replacement_of(fill, colors.shown) != nullptr)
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
// a seed or an override: a yellow that the library picks, for `warning` or as the partner of a
// blue, has no such contrast on white in any theme.
constexpr void remark_blends(report& out, const recipe& from, const palette& colors,
                             role fill) noexcept {
  const auto given = colors.find(fill);
  const bool chosen =
      (fill == roles::accent && given == colors.find(roles::brand)) ||
      (fill == roles::second && from.has_second && given == colors.find(roles::partner)) ||
      from.replacement_of(fill, colors.shown) != nullptr;
  if (!given || !chosen)
    return;
  finding worst{.what = finding::kind::blends, .first = fill, .first_color = *given};
  worst.needed = worst.got = for_marks.standard;
  for (const role& behind : surfaces)
    if (const hex under = colors.find(behind).value_or(*given); !from.exempts(fill, behind))
      if (const double now = contrast(*given, under); now < worst.got) {
        worst.second = behind;
        worst.second_color = under;
        worst.got = now;
      }
  if (worst.got < worst.needed)
    out.add(worst);
}

// The two most alike to some vision, of a set and what it keeps clear of, when the check asks
// less of them than would be good.
constexpr void remark_alike(report& out, const recipe& from, const palette& colors,
                            const addition& each) noexcept {
  if (each.how.how != rule::kind::categories)
    return;
  const auto set = colors.all(each.who);
  const category_options& options = each.how.options;
  finding worst{.what = finding::kind::alike};
  double least = 1; // of what is wanted
  // The check asks for `asked` of the first `kinds` visions: what is below that is a finding.
  const auto look = [&](const role& first, hex a, const role& second, hex b, double wanted,
                        double asked, int kinds) {
    const sights here(a), there(b);
    for (int who = 0; who < sights::kinds; ++who)
      if (const double now = color::delta_e_ok(here.by[who], there.by[who]);
          now < least * wanted && (who >= kinds || now >= asked) && !from.exempts(first, second)) {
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
             options.for_everyone(each.who.count) ? sights::kinds : 1);
    for (const role& avoided : each.how.avoid)
      if (const auto other = colors.find(avoided); other && !from.exempts(each.who, avoided))
        look(member, set[i], avoided, *other, kept_clear, kept_clear,
             clear_kinds(options, each.who.count, each.how.avoid.count));
  }
  if (least < 1)
    out.add(worst);
}

// For each status that a set was not told to keep clear of, the member nearest to it, when a
// person could take it for that status.
constexpr void remark_meaning(report& out, const recipe& from, const palette& colors,
                              const addition& each) noexcept {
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

// Whether something that is checked names a role: its own rule, another's, or a requirement.
constexpr bool is_checked(const recipe& from, const addition& role_added) noexcept {
  using kind = rule::kind;
  const rule& own = role_added.how;
  if (own.needs.count > 0 || own.how == kind::categories || own.how == kind::ink ||
      own.how == kind::step)
    return true;
  const std::string_view name = role_added.who.name;
  for (const requirement& each : from.requirements) {
    if (each.first.name == name)
      return true;
    for (const role& other : each.others)
      if (other.name == name)
        return true;
  }
  for (const addition& each : from.additions) {
    if (each.how.how == kind::ink && each.how.from.name == name)
      return true;
    if (each.how.how == kind::step && each.how.to.name == name)
      return true;
    for (const need& asked : each.how.needs)
      if (asked.other.name == name)
        return true;
  }
  return false;
}
} // namespace detail

// Everything wrong with a theme; nothing when it is fine. `colors` is what derive gave for
// `from`. The README has the stack it takes.
[[nodiscard]] constexpr report check(const recipe& from, const palette& colors) noexcept {
  detail::examination work(from, colors);
  for (int part = 0; part + 1 < detail::examination::parts(from); ++part)
    (void)work.run(part);
  report out = work.run(detail::examination::parts(from) - 1);
  if (from.expected != 0)
    detail::check_fingerprint(out, from);
  return out;
}

// What someone who chose these colors would want to know, though nothing is wrong:
// - `accent` moved away from the brand color, or `second` from a second color that was given;
// - a fill that the program chose (a brand color that did not move, an override) has less
//   contrast on a surface than a mark needs, so that its button wants an outline;
// - two of `accent`, `second` and `danger` are nearly one color;
// - two of a set, or one of it and a color it keeps clear of, look alike to some vision, where
//   the check asks less: of more than four with one lightness, of more than six, and of a set
//   that keeps clear of several colors;
// - a member of a set is close to a status color that the set was not told to keep clear of;
// - nothing checks a role of the recipe.
// An exempted pair, or a set exempted with itself, is left out.
[[nodiscard]] constexpr report remarks(const recipe& from, const palette& colors) noexcept {
  report out;
  detail::remark_moved(out, from, colors, roles::accent, roles::brand);
  if (from.has_second)
    detail::remark_moved(out, from, colors, roles::second, roles::partner);
  for (const role& fill :
       {roles::accent, roles::second, roles::success, roles::warning, roles::danger, roles::info})
    detail::remark_blends(out, from, colors, fill);
  constexpr role pairs[][2] = {{roles::accent, roles::danger},
                               {roles::second, roles::danger},
                               {roles::second, roles::accent}};
  for (const auto& pair : pairs) {
    const auto first = colors.find(pair[0]), second = colors.find(pair[1]);
    if (first && second && detail::close(*first, *second) && !from.exempts(pair[0], pair[1]))
      out.add({.what = finding::kind::close,
               .first = pair[0],
               .second = pair[1],
               .first_color = *first,
               .second_color = *second});
  }
  for (const addition& each : from.additions) {
    detail::remark_alike(out, from, colors, each);
    detail::remark_meaning(out, from, colors, each);
    if (!each.how.unchecked_on_purpose && !detail::is_checked(from, each))
      out.add({.what = finding::kind::unchecked, .first = role{each.who.name}});
  }
  return out;
}

} // namespace vtr::theme
