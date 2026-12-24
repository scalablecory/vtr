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
//   on everything it lies on, outlines, the focus ring, the three surfaces in order, and that
//   success, warning and danger can be told apart with normal, protan, deutan and tritan
//   vision;
// - what the recipe's rules promise of the colors their roles ended up with (readable_on,
//   apart_from, and that a set of categories can be told apart);
// - the recipe's own requirements;
// - that every given color is one sRGB has;
// - that the recipe makes sense: names that exist, no role given twice, nothing too long;
// - that the seeds still give what they gave when the recipe was saved, if it says so.
//
// `remarks` is for what is no fault: a red brand is close to the red of `danger`, and no
// color solves that.
#pragma once

#include <cstdint>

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

// The surface that a fill given by an override is closest to, when it is too close. A fill
// that a rule gave was moved until it stood out.
constexpr void remark_blends(report& out, const recipe& from, const palette& colors,
                             role fill) noexcept {
  const auto given = colors.find(fill);
  if (!given || from.replacement_of(fill, colors.shown) == nullptr)
    return;
  finding worst{.what = finding::kind::blends, .first = fill, .first_color = *given};
  worst.needed = worst.got = needed_difference(stands_out[colors.shown], *given);
  for (const role& behind : surfaces)
    if (const hex under = colors.find(behind).value_or(*given); !from.exempts(fill, behind))
      if (const double now = difference(*given, under); now < worst.got) {
        worst.second = behind;
        worst.second_color = under;
        worst.got = now;
      }
  if (worst.got < worst.needed)
    out.add(worst);
}

// The two most alike of a set that only normal vision was asked to tell apart.
constexpr void remark_alike(report& out, const recipe& from, const palette& colors,
                            const addition& each) noexcept {
  const category_options& options = each.how.options;
  if (!each.set || each.how.how != rule::kind::categories || options.for_everyone(each.who.count))
    return;
  const auto set = colors.all(each.who);
  finding worst{.what = finding::kind::alike, .got = options.least_between()};
  worst.needed = worst.got;
  sights seen[palette::most]{};
  for (std::size_t i = 0; i < set.size(); ++i) {
    seen[i] = sights(set[i]);
    for (std::size_t k = 0; k < i; ++k)
      for (int who = 0; who < sights::kinds; ++who)
        if (const double now = color::delta_e_ok(seen[i].by[who], seen[k].by[who]);
            now < worst.got) {
          worst.first = each.who[static_cast<int>(k)];
          worst.second = each.who[static_cast<int>(i)];
          worst.first_color = set[k];
          worst.second_color = set[i];
          worst.got = now;
          worst.who = sights::each[who];
        }
  }
  if (worst.got < worst.needed && !from.exempts(each.who, each.who))
    out.add(worst);
}
} // namespace detail

// Everything wrong with a theme; nothing when it is fine. `colors` is what derive gave for
// `from`. About 25 KiB of stack.
[[nodiscard]] constexpr report check(const recipe& from, const palette& colors) noexcept {
  detail::examination work(from, colors);
  for (int part = 0; part + 1 < detail::examination::parts(from); ++part)
    (void)work.run(part);
  report out = work.run(detail::examination::parts(from) - 1);
  if (from.expected != 0)
    detail::compare_fingerprint(out, from, fingerprint(from));
  return out;
}

// What someone who chose these colors would want to know, though nothing is wrong: `accent`
// moved away from the brand color, or `second` from a second color that was given; an override
// of either that hardly stands out from a surface; two of `accent`, `second` and `danger` that
// are nearly one color; and a set of more than four with one lightness, which some people
// cannot tell apart by color alone. An exempted pair, or a set exempted with itself, is left
// out.
[[nodiscard]] constexpr report remarks(const recipe& from, const palette& colors) noexcept {
  report out;
  detail::remark_moved(out, from, colors, roles::accent, roles::brand);
  if (from.has_second)
    detail::remark_moved(out, from, colors, roles::second, roles::partner);
  detail::remark_blends(out, from, colors, roles::accent);
  detail::remark_blends(out, from, colors, roles::second);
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
  for (const addition& each : from.additions)
    detail::remark_alike(out, from, colors, each);
  return out;
}

} // namespace vtr::theme
