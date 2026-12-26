// The library's own part of a theme, as two tables: the rule of each role of role.hpp's
// `roles`, in the order they are derived, and what must hold between those roles. A program
// that wants to know why a color is what it is reads them here; an override
// (recipe::with) takes the place of any row. A third color has two small tables of its own.
//
// The contrasts are WCAG 2.2's: 4.5 for text and 3 for outlines and the focus ring (criteria
// 1.4.3 and 1.4.11), 7 and 4.5 at level::high (1.4.6). The other numbers are this library's
// choice, made by eye on many brand colors and held by its tests on thousands.
#pragma once

#include <vtr/theme/requirement.hpp>
#include <vtr/theme/role.hpp>
#include <vtr/theme/rule.hpp>

namespace vtr::theme {

namespace detail {
// One of the library's own rules.
struct core_rule {
  role who;
  rule how;
  // False for a role added since the first version: a recipe that keeps an older fingerprint
  // (derive.hpp) reads no such role, and must not fail for it.
  bool in_fingerprint = true;
};

inline constexpr few_roles surfaces{roles::ground, roles::surface, roles::raised};

// Nearly grey, with a trace of the brand's hue.
constexpr rule neutral(by_mode<double> lightness, by_mode<double> chroma) noexcept {
  rule out = fixed(by_mode<tone>{tone{lightness.in_light, chroma.in_light, 0},
                                 tone{lightness.in_dark, chroma.in_dark, 0}});
  out.from = roles::brand; // whose hue it takes
  return out;
}

// A hue that people know the meaning of, turned a little when the brand has it too.
constexpr rule status(double hue, by_mode<double> lightness, by_mode<double> chroma) noexcept {
  return fixed(by_mode<tone>{tone{lightness.in_light, chroma.in_light, hue},
                             tone{lightness.in_dark, chroma.in_dark, hue}})
      .turned_from(roles::brand)
      .seen_on(surfaces);
}

// A little of a fill on `surface`. Text is readable on it, though no page needs that: on one
// of a middling color, where only white is readable or only black, it keeps `text_of` possible.
constexpr rule tint_of(role fill, by_mode<double> part) noexcept {
  return mix(roles::surface, fill, part).carries(roles::text);
}
// A fill's hue as text, readable on the surfaces and on its own tint.
constexpr rule text_of(role fill, role tint) noexcept {
  return like(fill).readable_on({roles::ground, roles::surface, roles::raised, tint});
}

inline constexpr double danger_hue = 26; // a red, before it is turned away from a red brand
inline constexpr by_mode<double> tint{0.10, 0.16};
inline constexpr by_mode<double> hover{0.045, 0.05}, active{0.09, 0.10};
// Between the status fills; the rules for `danger` and `info` aim at a little more than the
// check asks.
inline constexpr double told_apart = 0.05, told_apart_with_room = 0.055;
// A fill this close to what it lies on is lost in it.
inline constexpr double invisible = 0.03;
} // namespace detail

// The library's rules. The recipe gives `brand` and `partner`, which come first.
//
// Of the three surfaces, first in the table, those that a recipe does not override follow the
// one it does (detail/surfaces.hpp); the numbers here are for a recipe that overrides none.
inline constexpr detail::core_rule core_rules[] = {
    {roles::ground, detail::neutral({0.972, 0.165}, {0.006, 0.014})},
    {roles::surface, detail::neutral({0.988, 0.205}, {0.003, 0.016})},
    {roles::raised, detail::neutral({1.0, 0.25}, {0.0, 0.018})},
    // The contrast is there already, but on a page of a color that somebody gave.
    {roles::text,
     detail::neutral({0.21, 0.955}, {0.025, 0.006}).readable_on(detail::surfaces, for_text)},
    {roles::text_soft,
     mix(roles::surface, roles::text, {0.74, 0.78}).readable_on(detail::surfaces, for_text)},
    // WCAG's ratio flatters light text on black, so the dark theme's goes beyond it.
    {roles::text_faint,
     mix(roles::surface, roles::text, {0.58, 0.64}).readable_on(detail::surfaces, for_text)},
    {roles::disabled, mix(roles::surface, roles::text, 0.36)},
    {roles::border, mix(roles::surface, roles::text, {0.12, 0.13})},
    {roles::outline,
     mix(roles::surface, roles::text, 0.42).readable_on(detail::surfaces, for_marks)},

    {roles::accent, like(roles::brand).seen_on(detail::surfaces)},
    {roles::on_accent, ink_on(roles::accent)},
    {roles::accent_hover, step(roles::accent, roles::on_accent, detail::hover)},
    {roles::accent_active, step(roles::accent, roles::on_accent, detail::active)},
    {roles::accent_tint, detail::tint_of(roles::accent, detail::tint)},
    {roles::accent_text, detail::text_of(roles::accent, roles::accent_tint)},
    {roles::second, like(roles::partner).seen_on(detail::surfaces)},
    {roles::on_second, ink_on(roles::second)},
    {roles::second_hover, step(roles::second, roles::on_second, detail::hover)},
    {roles::second_active, step(roles::second, roles::on_second, detail::active)},
    {roles::second_tint, detail::tint_of(roles::second, detail::tint)},
    {roles::second_text, detail::text_of(roles::second, roles::second_tint)},
    {roles::focus, like(roles::accent).readable_on(detail::surfaces, for_marks)},

    // Each status is apart from those before it, and from a later one when the recipe gives it:
    // whichever of the four somebody chooses, the others make room.
    {roles::success,
     detail::status(150, {0.55, 0.69}, {0.14, 0.16})
         .apart_from({roles::warning, roles::danger, roles::info}, detail::told_apart_with_room)},
    {roles::on_success, ink_on(roles::success)},
    {roles::success_tint, detail::tint_of(roles::success, detail::tint)},
    {roles::success_text, detail::text_of(roles::success, roles::success_tint)},
    {roles::warning,
     detail::status(78, {0.80, 0.83}, {0.16, 0.155})
         .apart_from({roles::success, roles::danger, roles::info}, detail::told_apart_with_room)},
    {roles::on_warning, ink_on(roles::warning)},
    {roles::warning_tint, detail::tint_of(roles::warning, 0.16)},
    {roles::warning_text, detail::text_of(roles::warning, roles::warning_tint)},
    {roles::danger,
     detail::status(detail::danger_hue, {0.475, 0.57}, {0.19, 0.21})
         .turned_from({roles::brand, roles::warning})
         .apart_from({roles::success, roles::warning, roles::info}, detail::told_apart_with_room)},
    {roles::on_danger, ink_on(roles::danger)},
    {roles::danger_hover, step(roles::danger, roles::on_danger, detail::hover)},
    {roles::danger_active, step(roles::danger, roles::on_danger, detail::active)},
    {roles::danger_tint, detail::tint_of(roles::danger, detail::tint)},
    {roles::danger_text, detail::text_of(roles::danger, roles::danger_tint)},
    // Darker or lighter than `success` by what it takes to be apart from it.
    {roles::info, detail::status(245, {0.488, 0.728}, 0.13)
                      .apart_from({roles::success, roles::warning, roles::danger},
                                  detail::told_apart_with_room)},
    {roles::on_info, ink_on(roles::info)},
    {roles::info_tint, detail::tint_of(roles::info, detail::tint)},
    {roles::info_text, detail::text_of(roles::info, roles::info_tint)},
};

// The rules of a third color, after the others and only for a recipe that asks for one, which
// gives `other_partner`. Three strong colors are hard to tell apart: one that was found then
// steps aside, to the nearest shade that nobody takes for `accent`, `second` or `danger`, when
// that is not far (detail/derivation.hpp). One that the program gives does not.
inline constexpr detail::core_rule third_rules[] = {
    {roles::third, like(roles::other_partner).seen_on(detail::surfaces)},
    {roles::on_third, ink_on(roles::third)},
    {roles::third_hover, step(roles::third, roles::on_third, detail::hover)},
    {roles::third_active, step(roles::third, roles::on_third, detail::active)},
    {roles::third_tint, detail::tint_of(roles::third, detail::tint)},
    {roles::third_text, detail::text_of(roles::third, roles::third_tint)},
};
// And what must hold of it. How far it is from the others is a remark (check.hpp), as it is of
// the second.
inline constexpr requirement third_requirements[] = {
    contrast(roles::on_third, {roles::third, roles::third_hover, roles::third_active}),
    contrast(roles::third_text, detail::surfaces),
    contrast(roles::third_text, roles::third_tint),
    seen(roles::third, detail::surfaces, detail::invisible),
    seen(roles::third_hover, detail::surfaces, detail::invisible),
    seen(roles::third_active, detail::surfaces, detail::invisible),
};

// What every theme must satisfy, beside the recipe's own requirements. One more is not in the
// table: of two surfaces that the recipe gives, the one in front is not the darker one.
inline constexpr requirement core_requirements[] = {
    contrast(roles::text, detail::surfaces),
    contrast(roles::text_soft, detail::surfaces),
    contrast(roles::text_faint, detail::surfaces),
    contrast(roles::outline, detail::surfaces, for_marks),
    contrast(roles::focus, detail::surfaces, for_marks),
    contrast(roles::on_accent, {roles::accent, roles::accent_hover, roles::accent_active}),
    contrast(roles::accent_text, detail::surfaces),
    contrast(roles::accent_text, roles::accent_tint),
    contrast(roles::on_second, {roles::second, roles::second_hover, roles::second_active}),
    contrast(roles::second_text, detail::surfaces),
    contrast(roles::second_text, roles::second_tint),
    contrast(roles::on_success, roles::success),
    contrast(roles::success_text, detail::surfaces),
    contrast(roles::success_text, roles::success_tint),
    contrast(roles::on_warning, roles::warning),
    contrast(roles::warning_text, detail::surfaces),
    contrast(roles::warning_text, roles::warning_tint),
    contrast(roles::on_danger, {roles::danger, roles::danger_hover, roles::danger_active}),
    contrast(roles::danger_text, detail::surfaces),
    contrast(roles::danger_text, roles::danger_tint),
    contrast(roles::on_info, roles::info),
    contrast(roles::info_text, detail::surfaces),
    contrast(roles::info_text, roles::info_tint),
    apart(roles::success, {roles::warning, roles::danger}, detail::told_apart),
    apart(roles::warning, roles::danger, detail::told_apart),
    apart(roles::info, {roles::success, roles::warning, roles::danger}, detail::told_apart),
    // The rules keep the fills much farther away; this is for overrides.
    seen(roles::accent, detail::surfaces, detail::invisible),
    seen(roles::accent_hover, detail::surfaces, detail::invisible),
    seen(roles::accent_active, detail::surfaces, detail::invisible),
    seen(roles::second, detail::surfaces, detail::invisible),
    seen(roles::second_hover, detail::surfaces, detail::invisible),
    seen(roles::second_active, detail::surfaces, detail::invisible),
    seen(roles::success, detail::surfaces, detail::invisible),
    seen(roles::warning, detail::surfaces, detail::invisible),
    seen(roles::danger, detail::surfaces, detail::invisible),
    seen(roles::danger_hover, detail::surfaces, detail::invisible),
    seen(roles::danger_active, detail::surfaces, detail::invisible),
    seen(roles::info, detail::surfaces, detail::invisible),
};

} // namespace vtr::theme
